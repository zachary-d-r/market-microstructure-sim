// Unit tests for ReplayEngine, Event and ReplayResult.
//
// ReplayEngine::replay(book, events):
// - validates the whole stream first: sequence numbers must be strictly
//   increasing (gaps allowed). An invalid stream is not processed at all.
// - then dispatches each event (Submit / Cancel / Modify) to the book,
//   counting processed and accepted events and collecting every trade in
//   execution order.
//
// Observing the book: there is no public way to list resting orders, so the
// final state is read by sweeping each side with one huge aggressive order
// (drain). The trades it returns list every resting order in priority order
// with its remaining quantity. Draining changes the book, so it is always the
// last step of a test.

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <random>
#include <vector>

#include "order_book.hpp"
#include "replay_engine.hpp"
#include "types.hpp"

namespace {

constexpr Quantity kQty = 10;
constexpr SequenceNumber kMaxSeq = std::numeric_limits<SequenceNumber>::max();

// IDs used by drain probes; far away from any ID a test uses.
constexpr OrderId kDrainBuyId  = 4'000'000'000u;
constexpr OrderId kDrainSellId = 4'000'000'001u;

Order makeOrder(OrderId id, Price price, Quantity qty, Side side,
                OrderType type = OrderType::Limit) {
    Order o{};
    o.id        = id;
    o.price     = price;
    o.quantity  = qty;
    o.side      = side;
    o.orderType = type;
    return o;
}

Event makeEvent(SequenceNumber seq, EventType type, const Order& order) {
    Event e{};
    e.sequenceNumber = seq;
    e.order          = order;
    e.eventType      = type;
    return e;
}

Event submitLimit(SequenceNumber seq, OrderId id, Price price, Quantity qty, Side side) {
    return makeEvent(seq, EventType::Submit, makeOrder(id, price, qty, side));
}

Event submitMarket(SequenceNumber seq, OrderId id, Quantity qty, Side side) {
    return makeEvent(seq, EventType::Submit, makeOrder(id, 0, qty, side, OrderType::Market));
}

Event cancelEvent(SequenceNumber seq, OrderId id) {
    return makeEvent(seq, EventType::Cancel, makeOrder(id, 0, 0, Side::Buy));
}

Event modifyEvent(SequenceNumber seq, OrderId id, Price price, Quantity qty) {
    return makeEvent(seq, EventType::Modify, makeOrder(id, price, qty, Side::Buy));
}

// Build a stream of non-crossing limit orders with the given sequence numbers.
// Even positions are bids below 10000, odd positions asks above it.
std::vector<Event> quietStream(const std::vector<SequenceNumber>& seqs) {
    std::vector<Event> events;
    for (std::size_t i = 0; i < seqs.size(); ++i) {
        const OrderId id = static_cast<OrderId>(i + 1);
        const Side side = (i % 2 == 0) ? Side::Buy : Side::Sell;
        const Price price = (side == Side::Buy) ? 9900 - static_cast<Price>(i % 50)
                                                : 10100 + static_cast<Price>(i % 50);
        events.push_back(submitLimit(seqs[i], id, price, kQty, side));
    }
    return events;
}

struct ExpectedTrade {
    OrderId  maker;
    OrderId  taker;
    Price    price;
    Quantity quantity;
    Side     takerSide;
};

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

void expectSameTrades(const std::vector<Trade>& a, const std::vector<Trade>& b) {
    ASSERT_EQ(a.size(), b.size()) << "different number of trades";
    for (std::size_t i = 0; i < a.size(); ++i) {
        SCOPED_TRACE(::testing::Message() << "trade #" << i);
        EXPECT_EQ(a[i].makerOrderId, b[i].makerOrderId);
        EXPECT_EQ(a[i].takerOrderId, b[i].takerOrderId);
        EXPECT_EQ(a[i].price, b[i].price);
        EXPECT_EQ(a[i].quantity, b[i].quantity);
        EXPECT_EQ(a[i].takerSide, b[i].takerSide);
    }
}

// Everything observable about a book. Capturing it DRAINS the book.
struct BookState {
    std::optional<Price>  bestBid;
    std::optional<Price>  bestAsk;
    std::optional<Price>  spread;
    std::optional<double> midprice;
    std::vector<Trade>    restingAsks;   // priority order, remaining qty
    std::vector<Trade>    restingBids;   // priority order, remaining qty
};

BookState captureAndDrain(OrderBook& book) {
    BookState state;
    state.bestBid  = book.bestBid();
    state.bestAsk  = book.bestAsk();
    state.spread   = book.spread();
    state.midprice = book.midprice();
    state.restingAsks = book.submitOrder(makeOrder(kDrainBuyId, std::numeric_limits<Price>::max(),
                                                   std::numeric_limits<Quantity>::max(), Side::Buy)).trades;
    book.cancelOrder(kDrainBuyId);
    state.restingBids = book.submitOrder(makeOrder(kDrainSellId, 1,
                                                   std::numeric_limits<Quantity>::max(), Side::Sell)).trades;
    book.cancelOrder(kDrainSellId);
    return state;
}

void expectSameState(const BookState& a, const BookState& b) {
    EXPECT_EQ(a.bestBid, b.bestBid);
    EXPECT_EQ(a.bestAsk, b.bestAsk);
    EXPECT_EQ(a.spread, b.spread);
    EXPECT_EQ(a.midprice, b.midprice);
    {
        SCOPED_TRACE("resting asks");
        expectSameTrades(a.restingAsks, b.restingAsks);
    }
    {
        SCOPED_TRACE("resting bids");
        expectSameTrades(a.restingBids, b.restingBids);
    }
}

void expectEmptyBook(const OrderBook& book) {
    EXPECT_EQ(book.bestBid(), std::nullopt);
    EXPECT_EQ(book.bestAsk(), std::nullopt);
    EXPECT_EQ(book.spread(), std::nullopt);
    EXPECT_EQ(book.midprice(), std::nullopt);
}

void expectSameEvents(const std::vector<Event>& a, const std::vector<Event>& b) {
    ASSERT_EQ(a.size(), b.size());
    for (std::size_t i = 0; i < a.size(); ++i) {
        SCOPED_TRACE(::testing::Message() << "event #" << i);
        EXPECT_EQ(a[i].sequenceNumber, b[i].sequenceNumber);
        EXPECT_EQ(a[i].eventType, b[i].eventType);
        EXPECT_EQ(a[i].order.id, b[i].order.id);
        EXPECT_EQ(a[i].order.price, b[i].order.price);
        EXPECT_EQ(a[i].order.quantity, b[i].order.quantity);
        EXPECT_EQ(a[i].order.side, b[i].order.side);
        EXPECT_EQ(a[i].order.orderType, b[i].order.orderType);
    }
}

// Seeded mixed stream: limit and market submits, cancels and modifies of
// earlier IDs, with some deliberately invalid events mixed in.
std::vector<Event> seededStream(std::uint64_t seed, std::size_t count) {
    std::mt19937_64 rng(seed);
    std::uniform_int_distribution<int>      actionDist(0, 99);
    std::uniform_int_distribution<Price>    priceDist(9950, 10050);
    std::uniform_int_distribution<Quantity> qtyDist(1, 20);
    std::uniform_int_distribution<SequenceNumber> gapDist(1, 3);
    std::bernoulli_distribution             buyDist(0.5);

    std::vector<Event> events;
    SequenceNumber seq = 0;
    for (std::size_t i = 0; i < count; ++i) {
        const OrderId id = static_cast<OrderId>(i + 1);
        std::uniform_int_distribution<OrderId> targetDist(1, id);
        const int action = actionDist(rng);
        const Price price = priceDist(rng);
        const Quantity qty = qtyDist(rng);
        const OrderId target = targetDist(rng);
        const Side side = buyDist(rng) ? Side::Buy : Side::Sell;
        if (action < 50) {
            events.push_back(submitLimit(seq, id, price, qty, side));
        } else if (action < 60) {
            events.push_back(submitMarket(seq, id, qty, side));
        } else if (action < 75) {
            events.push_back(cancelEvent(seq, target));
        } else if (action < 92) {
            events.push_back(modifyEvent(seq, target, price, qty));
        } else if (action < 96) {
            events.push_back(submitLimit(seq, id, price, 0, side));   // invalid qty
        } else {
            events.push_back(makeEvent(seq, static_cast<EventType>(7), makeOrder(id, price, qty, side)));
        }
        seq += gapDist(rng);
    }
    return events;
}

class ReplayEngineTest : public ::testing::Test {
protected:
    OrderBook    book;
    ReplayEngine engine;

    ReplayResult replay(const std::vector<Event>& events) {
        return engine.replay(book, events);
    }
};

}  // namespace

// ===========================================================================
// 1. Stream validation
// ===========================================================================

// An empty stream has nothing out of order, so it is valid with zero counts.
TEST_F(ReplayEngineTest, EmptyStreamIsValid) {
    const ReplayResult r = replay({});
    EXPECT_TRUE(r.streamValidity);
    EXPECT_EQ(r.eventsProcessed, 0u);
    EXPECT_EQ(r.eventsAccepted, 0u);
    EXPECT_TRUE(r.trades.empty());
    expectEmptyBook(book);
}

// One event cannot be out of order.
TEST_F(ReplayEngineTest, SingleEventStreamIsValid) {
    const ReplayResult r = replay({submitLimit(42, 1, 9900, kQty, Side::Buy)});
    EXPECT_TRUE(r.streamValidity);
    EXPECT_EQ(r.eventsProcessed, 1u);
    EXPECT_EQ(r.eventsAccepted, 1u);
    EXPECT_EQ(book.bestBid(), std::optional<Price>{9900});
}

// Sequence number 0 is a normal value, not a sentinel.
TEST_F(ReplayEngineTest, SequenceStartingAtZeroIsValid) {
    const ReplayResult r = replay(quietStream({0, 1, 2}));
    EXPECT_TRUE(r.streamValidity);
    EXPECT_EQ(r.eventsProcessed, 3u);
}

TEST_F(ReplayEngineTest, StrictlyIncreasingSequenceIsValid) {
    const ReplayResult r = replay(quietStream({10, 11, 12, 13, 14}));
    EXPECT_TRUE(r.streamValidity);
    EXPECT_EQ(r.eventsProcessed, 5u);
    EXPECT_EQ(r.eventsAccepted, 5u);
}

// Gaps are allowed (feeds skip numbers); only order matters.
TEST_F(ReplayEngineTest, GapsInSequenceArePermitted) {
    const ReplayResult r = replay(quietStream({0, 5, 100, 101, 1'000'000}));
    EXPECT_TRUE(r.streamValidity);
    EXPECT_EQ(r.eventsProcessed, 5u);
}

// Equal sequence numbers are ambiguous ordering: invalid.
TEST_F(ReplayEngineTest, DuplicateSequenceNumberInvalidatesStream) {
    const ReplayResult r = replay(quietStream({0, 1, 1, 2}));
    EXPECT_FALSE(r.streamValidity);
}

TEST_F(ReplayEngineTest, DecreasingSequenceNumberInvalidatesStream) {
    EXPECT_FALSE(replay(quietStream({5, 4})).streamValidity);
    EXPECT_FALSE(replay(quietStream({0, 10, 9, 11})).streamValidity);
}

// The check must cover the whole stream, not just the start.
TEST_F(ReplayEngineTest, InvalidOrderingNearEndOfLongStreamIsDetected) {
    std::vector<SequenceNumber> seqs;
    for (SequenceNumber s = 0; s < 1000; ++s) {
        seqs.push_back(s);
    }
    seqs[998] = 997;   // duplicate of the previous number, two from the end
    const ReplayResult r = replay(quietStream(seqs));
    EXPECT_FALSE(r.streamValidity);
    EXPECT_EQ(r.eventsProcessed, 0u);
    expectEmptyBook(book);
}

// Values at the top of uint64_t must compare correctly (no overflow tricks
// such as checking seq[i] == seq[i-1] + 1, and no wrap-around).
TEST_F(ReplayEngineTest, SequenceNumbersNearUint64MaxAreHandled) {
    {
        OrderBook b;
        ReplayEngine e;
        EXPECT_TRUE(e.replay(b, quietStream({kMaxSeq - 2, kMaxSeq - 1, kMaxSeq})).streamValidity);
    }
    {
        OrderBook b;
        ReplayEngine e;
        EXPECT_TRUE(e.replay(b, quietStream({0, kMaxSeq})).streamValidity);
    }
    {
        OrderBook b;
        ReplayEngine e;
        EXPECT_FALSE(e.replay(b, quietStream({kMaxSeq, 0})).streamValidity);       // wrap
    }
    {
        OrderBook b;
        ReplayEngine e;
        EXPECT_FALSE(e.replay(b, quietStream({kMaxSeq - 1, kMaxSeq, kMaxSeq})).streamValidity);
    }
}

// An invalid stream reports nothing: no processed or accepted events and no
// trades, even though its valid prefix would have traded.
TEST_F(ReplayEngineTest, InvalidStreamProducesZeroCountersAndNoTrades) {
    const std::vector<Event> events = {
        submitLimit(0, 1, 10100, 5, Side::Sell),
        submitLimit(1, 2, 10100, 5, Side::Buy),     // would trade
        submitLimit(1, 3, 9900, 5, Side::Buy),      // duplicate seq
    };
    const ReplayResult r = replay(events);
    EXPECT_FALSE(r.streamValidity);
    EXPECT_EQ(r.eventsProcessed, 0u);
    EXPECT_EQ(r.eventsAccepted, 0u);
    EXPECT_TRUE(r.trades.empty());
}

// An invalid stream must not touch an existing book at all, even when the
// bad sequence number is the very last event.
TEST_F(ReplayEngineTest, InvalidStreamLeavesExistingBookUnchanged) {
    ASSERT_TRUE(book.submitOrder(makeOrder(1, 9900, 5, Side::Buy)).orderAccepted);
    ASSERT_TRUE(book.submitOrder(makeOrder(2, 9900, 6, Side::Buy)).orderAccepted);
    ASSERT_TRUE(book.submitOrder(makeOrder(3, 10100, 7, Side::Sell)).orderAccepted);

    std::vector<Event> events = {
        cancelEvent(0, 1),
        modifyEvent(1, 2, 9950, 2),
        submitLimit(2, 4, 9900, 9, Side::Sell),     // would trade
        submitMarket(3, 5, 3, Side::Buy),           // would trade
    };
    for (SequenceNumber s = 4; s < 200; ++s) {
        events.push_back(submitLimit(s, static_cast<OrderId>(100 + s), 9800, 1, Side::Buy));
    }
    events.push_back(submitLimit(150, 999, 9800, 1, Side::Buy));   // late violation

    const ReplayResult r = replay(events);
    EXPECT_FALSE(r.streamValidity);
    EXPECT_EQ(r.eventsProcessed, 0u);

    const BookState state = captureAndDrain(book);
    EXPECT_EQ(state.bestBid, std::optional<Price>{9900});
    EXPECT_EQ(state.bestAsk, std::optional<Price>{10100});
    expectTrades(state.restingAsks, {{3, kDrainBuyId, 10100, 7, Side::Buy}});
    expectTrades(state.restingBids, {{1, kDrainSellId, 9900, 5, Side::Sell},
                                     {2, kDrainSellId, 9900, 6, Side::Sell}});
}

// ===========================================================================
// 2. Event dispatching (processEvent and replay)
// ===========================================================================

// Submit events reach submitOrder for limit buys and sells.
TEST_F(ReplayEngineTest, SubmitDispatchesLimitBuyAndSell) {
    const OrderResult buy  = engine.processEvent(book, submitLimit(0, 1, 9900, kQty, Side::Buy));
    const OrderResult sell = engine.processEvent(book, submitLimit(1, 2, 10100, kQty, Side::Sell));
    EXPECT_TRUE(buy.orderAccepted);
    EXPECT_TRUE(sell.orderAccepted);
    EXPECT_EQ(book.bestBid(), std::optional<Price>{9900});
    EXPECT_EQ(book.bestAsk(), std::optional<Price>{10100});
}

// Submit events carry the order type through, so market orders match.
TEST_F(ReplayEngineTest, SubmitDispatchesMarketOrders) {
    const ReplayResult r = replay({
        submitLimit(0, 1, 10100, 5, Side::Sell),
        submitLimit(1, 2, 9900, 5, Side::Buy),
        submitMarket(2, 3, 3, Side::Buy),
        submitMarket(3, 4, 8, Side::Sell),
    });
    EXPECT_TRUE(r.streamValidity);
    EXPECT_EQ(r.eventsAccepted, 4u);
    expectTrades(r.trades, {{1, 3, 10100, 3, Side::Buy},
                            {2, 4, 9900, 5, Side::Sell}});
    EXPECT_EQ(book.bestBid(), std::nullopt);              // market remainder discarded
    EXPECT_EQ(book.bestAsk(), std::optional<Price>{10100});
}

// Cancel events remove resting orders.
TEST_F(ReplayEngineTest, CancelDispatchRemovesOrder) {
    ASSERT_TRUE(engine.processEvent(book, submitLimit(0, 1, 9900, kQty, Side::Buy)).orderAccepted);
    const OrderResult r = engine.processEvent(book, cancelEvent(1, 1));
    EXPECT_TRUE(r.orderAccepted);
    EXPECT_TRUE(r.trades.empty());
    expectEmptyBook(book);
}

TEST_F(ReplayEngineTest, CancelOfNonexistentOrderIsRejected) {
    ASSERT_TRUE(engine.processEvent(book, submitLimit(0, 1, 9900, kQty, Side::Buy)).orderAccepted);
    const OrderResult r = engine.processEvent(book, cancelEvent(1, 2));
    EXPECT_FALSE(r.orderAccepted);
    EXPECT_TRUE(r.trades.empty());
    EXPECT_EQ(book.bestBid(), std::optional<Price>{9900});
}

// Modify events reach modifyOrder with the event's price and quantity.
TEST_F(ReplayEngineTest, ModifyDispatchUpdatesOrder) {
    const ReplayResult r = replay({
        submitLimit(0, 1, 9900, 5, Side::Buy),
        modifyEvent(1, 1, 9950, 8),
    });
    EXPECT_EQ(r.eventsAccepted, 2u);
    EXPECT_TRUE(r.trades.empty());
    const BookState state = captureAndDrain(book);
    EXPECT_EQ(state.bestBid, std::optional<Price>{9950});
    expectTrades(state.restingBids, {{1, kDrainSellId, 9950, 8, Side::Sell}});
}

// The Side in a Modify event is not used: the order keeps its own side.
TEST_F(ReplayEngineTest, ModifyIgnoresEventSide) {
    Event modifySell = modifyEvent(1, 1, 10200, 5);
    modifySell.order.side = Side::Buy;   // the resting order is a sell
    const ReplayResult r = replay({submitLimit(0, 1, 10100, 5, Side::Sell), modifySell});
    EXPECT_EQ(r.eventsAccepted, 2u);
    EXPECT_EQ(book.bestAsk(), std::optional<Price>{10200});
    EXPECT_EQ(book.bestBid(), std::nullopt);
}

// A modify that crosses the spread trades, and the trades are reported.
TEST_F(ReplayEngineTest, CrossingModifyGeneratesTrades) {
    const ReplayResult r = replay({
        submitLimit(0, 1, 9900, 5, Side::Buy),
        submitLimit(1, 2, 10100, 3, Side::Sell),
        modifyEvent(2, 1, 10100, 5),
    });
    EXPECT_EQ(r.eventsAccepted, 3u);
    expectTrades(r.trades, {{2, 1, 10100, 3, Side::Buy}});
    EXPECT_EQ(book.bestBid(), std::optional<Price>{10100});   // 2 left resting
    EXPECT_EQ(book.bestAsk(), std::nullopt);
}

// Unknown EventType values are rejected and do nothing, even if the order
// they carry would cross the book.
TEST_F(ReplayEngineTest, InvalidEventTypeIsRejectedWithoutSideEffects) {
    ASSERT_TRUE(book.submitOrder(makeOrder(1, 10100, 5, Side::Sell)).orderAccepted);
    for (std::uint8_t raw : {std::uint8_t{3}, std::uint8_t{255}}) {
        SCOPED_TRACE(::testing::Message() << "raw event type " << int{raw});
        const Event bad = makeEvent(0, static_cast<EventType>(raw),
                                    makeOrder(2, 10100, 5, Side::Buy));
        const OrderResult r = engine.processEvent(book, bad);
        EXPECT_FALSE(r.orderAccepted);
        EXPECT_TRUE(r.trades.empty());
    }
    const ReplayResult rr = replay({makeEvent(5, static_cast<EventType>(3),
                                              makeOrder(3, 10100, 5, Side::Buy))});
    EXPECT_TRUE(rr.streamValidity);
    EXPECT_EQ(rr.eventsProcessed, 1u);
    EXPECT_EQ(rr.eventsAccepted, 0u);
    EXPECT_TRUE(rr.trades.empty());
    const BookState state = captureAndDrain(book);
    expectTrades(state.restingAsks, {{1, kDrainBuyId, 10100, 5, Side::Buy}});
    EXPECT_TRUE(state.restingBids.empty());
}

// Cancel results never carry trades, accepted or not.
TEST_F(ReplayEngineTest, CancelResultsHaveEmptyTradeVector) {
    ASSERT_TRUE(engine.processEvent(book, submitLimit(0, 1, 9900, kQty, Side::Buy)).orderAccepted);
    EXPECT_TRUE(engine.processEvent(book, cancelEvent(1, 1)).trades.empty());
    EXPECT_TRUE(engine.processEvent(book, cancelEvent(2, 1)).trades.empty());
    EXPECT_TRUE(engine.processEvent(book, cancelEvent(3, 77)).trades.empty());
}

// ===========================================================================
// 3. Replay aggregation
// ===========================================================================

TEST_F(ReplayEngineTest, AllAcceptedEventsCounted) {
    const ReplayResult r = replay(quietStream({0, 1, 2, 3, 4, 5, 6}));
    EXPECT_EQ(r.eventsProcessed, 7u);
    EXPECT_EQ(r.eventsAccepted, 7u);
    EXPECT_TRUE(r.trades.empty());
}

// Rejected = processed - accepted (ReplayResult has no separate counter).
TEST_F(ReplayEngineTest, AllRejectedEventsCounted) {
    const ReplayResult r = replay({
        cancelEvent(0, 1),                               // nothing to cancel
        modifyEvent(1, 1, 9900, 5),                      // nothing to modify
        submitLimit(2, 1, 9900, 0, Side::Buy),           // zero quantity
        submitLimit(3, 2, -5, 5, Side::Sell),            // bad price
        makeEvent(4, static_cast<EventType>(9), makeOrder(3, 9900, 5, Side::Buy)),
    });
    EXPECT_TRUE(r.streamValidity);
    EXPECT_EQ(r.eventsProcessed, 5u);
    EXPECT_EQ(r.eventsAccepted, 0u);
    EXPECT_EQ(r.eventsProcessed - r.eventsAccepted, 5u);
    expectEmptyBook(book);
}

TEST_F(ReplayEngineTest, MixedAcceptedAndRejectedCounted) {
    const ReplayResult r = replay({
        submitLimit(0, 1, 9900, 5, Side::Buy),           // ok
        submitLimit(1, 1, 9800, 5, Side::Buy),           // duplicate id
        cancelEvent(2, 1),                               // ok
        cancelEvent(3, 1),                               // already gone
        submitLimit(4, 2, 10100, 5, Side::Sell),         // ok
        modifyEvent(5, 2, 10200, 3),                     // ok
        modifyEvent(6, 9, 10200, 3),                     // unknown id
    });
    EXPECT_EQ(r.eventsProcessed, 7u);
    EXPECT_EQ(r.eventsAccepted, 4u);
    EXPECT_EQ(r.eventsProcessed - r.eventsAccepted, 3u);
}

// A rejected event in the middle must not stop the rest of the replay.
TEST_F(ReplayEngineTest, RejectedEventDoesNotStopReplay) {
    const ReplayResult r = replay({
        submitLimit(0, 1, 10100, 5, Side::Sell),
        cancelEvent(1, 99),                              // rejected
        submitLimit(2, 2, 10100, 0, Side::Buy),          // rejected
        submitLimit(3, 3, 10100, 5, Side::Buy),          // still processed, trades
    });
    EXPECT_EQ(r.eventsProcessed, 4u);
    EXPECT_EQ(r.eventsAccepted, 2u);
    expectTrades(r.trades, {{1, 3, 10100, 5, Side::Buy}});
}

// Trades from several events are all collected, in event order.
TEST_F(ReplayEngineTest, TradesFromMultipleEventsCollectedInOrder) {
    const ReplayResult r = replay({
        submitLimit(0, 1, 10100, 5, Side::Sell),
        submitLimit(1, 2, 9900, 5, Side::Buy),
        submitLimit(2, 3, 10100, 2, Side::Buy),          // trade 1
        submitLimit(3, 4, 9900, 4, Side::Sell),          // trade 2
        submitMarket(4, 5, 1, Side::Buy),                // trade 3
    });
    expectTrades(r.trades, {{1, 3, 10100, 2, Side::Buy},
                            {2, 4, 9900, 4, Side::Sell},
                            {1, 5, 10100, 1, Side::Buy}});
}

// One event producing several trades: all of them, in execution order.
TEST_F(ReplayEngineTest, MultipleTradesFromSingleEvent) {
    const ReplayResult r = replay({
        submitLimit(0, 1, 10200, 4, Side::Sell),
        submitLimit(1, 2, 10100, 3, Side::Sell),
        submitLimit(2, 3, 10100, 2, Side::Sell),
        submitLimit(3, 4, 10200, 6, Side::Sell),
        submitLimit(4, 5, 10200, 12, Side::Buy),
    });
    expectTrades(r.trades, {{2, 5, 10100, 3, Side::Buy},
                            {3, 5, 10100, 2, Side::Buy},
                            {1, 5, 10200, 4, Side::Buy},
                            {4, 5, 10200, 3, Side::Buy}});
}

// Every trade field survives aggregation, for buy and sell takers, and for a
// trade produced by a modify.
TEST_F(ReplayEngineTest, TradeFieldsPreservedThroughReplay) {
    const ReplayResult r = replay({
        submitLimit(0, 11, 10150, 8, Side::Sell),
        submitLimit(1, 33, 9850, 2, Side::Buy),
        submitLimit(2, 22, 10400, 3, Side::Buy),
        submitLimit(3, 44, 9000, 2, Side::Sell),
        submitLimit(4, 55, 10300, 4, Side::Sell),
        submitLimit(5, 66, 9800, 1, Side::Buy),
        modifyEvent(6, 55, 9700, 4),
    });
    expectTrades(r.trades, {{11, 22, 10150, 3, Side::Buy},
                            {33, 44, 9850, 2, Side::Sell},
                            {66, 55, 9800, 1, Side::Sell}});
}

TEST_F(ReplayEngineTest, NoExecutionsGiveEmptyTradeVector) {
    const ReplayResult r = replay({
        submitLimit(0, 1, 9900, 5, Side::Buy),
        submitLimit(1, 2, 10100, 5, Side::Sell),
        modifyEvent(2, 1, 9950, 5),
        cancelEvent(3, 2),
        submitMarket(4, 3, 5, Side::Buy),                // no asks left
    });
    EXPECT_TRUE(r.streamValidity);
    EXPECT_EQ(r.eventsAccepted, 5u);
    EXPECT_TRUE(r.trades.empty());
}

// replay() takes the events by const reference; their contents must not
// change, field by field.
TEST_F(ReplayEngineTest, InputEventsAreUnchanged) {
    const std::vector<Event> original = seededStream(11, 200);
    const std::vector<Event> events = original;
    replay(events);
    expectSameEvents(events, original);
}

// ===========================================================================
// 4. Order book integration
// ===========================================================================

// A scripted mix of submit, cancel and modify with the exact final book.
TEST_F(ReplayEngineTest, MixedStreamProducesExpectedFinalBook) {
    const ReplayResult r = replay({
        submitLimit(0, 1, 9900, 5, Side::Buy),
        submitLimit(1, 2, 9900, 5, Side::Buy),
        submitLimit(2, 3, 9800, 5, Side::Buy),
        submitLimit(3, 4, 10100, 5, Side::Sell),
        submitLimit(4, 5, 10200, 5, Side::Sell),
        cancelEvent(5, 2),                               // bids 9900: [1]
        modifyEvent(6, 3, 9900, 4),                      // bids 9900: [1, 3]
        modifyEvent(7, 5, 10100, 5),                     // asks 10100: [4, 5]
        submitLimit(8, 6, 10100, 7, Side::Buy),          // takes 4 (5) + 5 (2)
    });
    EXPECT_EQ(r.eventsAccepted, 9u);
    expectTrades(r.trades, {{4, 6, 10100, 5, Side::Buy},
                            {5, 6, 10100, 2, Side::Buy}});
    const BookState state = captureAndDrain(book);
    EXPECT_EQ(state.bestBid, std::optional<Price>{9900});
    EXPECT_EQ(state.bestAsk, std::optional<Price>{10100});
    expectTrades(state.restingAsks, {{5, kDrainBuyId, 10100, 3, Side::Buy}});
    expectTrades(state.restingBids, {{1, kDrainSellId, 9900, 5, Side::Sell},
                                     {3, kDrainSellId, 9900, 4, Side::Sell}});
}

// Price-time priority holds across events: time order is event order, and a
// size increase loses priority.
TEST_F(ReplayEngineTest, PriceTimePriorityPreservedAcrossEvents) {
    const ReplayResult r = replay({
        submitLimit(0, 1, 10100, 5, Side::Sell),
        submitLimit(1, 2, 10100, 5, Side::Sell),
        submitLimit(2, 3, 10050, 5, Side::Sell),
        submitLimit(3, 4, 10100, 5, Side::Sell),
        modifyEvent(4, 1, 10100, 6),                     // increase: to the back
        submitLimit(5, 5, 10100, 16, Side::Buy),
    });
    expectTrades(r.trades, {{3, 5, 10050, 5, Side::Buy},
                            {2, 5, 10100, 5, Side::Buy},
                            {4, 5, 10100, 5, Side::Buy},
                            {1, 5, 10100, 1, Side::Buy}});
}

// Partial fills leave exactly the right remaining quantities.
TEST_F(ReplayEngineTest, PartialExecutionsLeaveCorrectRemainders) {
    replay({
        submitLimit(0, 1, 10100, 10, Side::Sell),
        submitLimit(1, 2, 10200, 10, Side::Sell),
        submitLimit(2, 3, 10100, 4, Side::Buy),          // 1: 10 -> 6
        submitMarket(3, 4, 9, Side::Buy),                // 1: 6 -> 0, 2: 10 -> 7
    });
    const BookState state = captureAndDrain(book);
    expectTrades(state.restingAsks, {{2, kDrainBuyId, 10200, 7, Side::Buy}});
    EXPECT_TRUE(state.restingBids.empty());
}

// Fully executed orders are gone: a later cancel or modify event fails.
TEST_F(ReplayEngineTest, FullyExecutedOrdersAreRemoved) {
    const ReplayResult r = replay({
        submitLimit(0, 1, 10100, 5, Side::Sell),
        submitLimit(1, 2, 10100, 5, Side::Buy),
        cancelEvent(2, 1),
        cancelEvent(3, 2),
        modifyEvent(4, 1, 10100, 5),
    });
    EXPECT_EQ(r.eventsAccepted, 2u);
    expectEmptyBook(book);
}

// Final observation values match the final state.
TEST_F(ReplayEngineTest, ObservationsReflectFinalState) {
    replay({
        submitLimit(0, 1, 9900, 5, Side::Buy),
        submitLimit(1, 2, 9950, 5, Side::Buy),
        submitLimit(2, 3, 10100, 5, Side::Sell),
        submitLimit(3, 4, 10050, 5, Side::Sell),
        cancelEvent(4, 2),
        submitMarket(5, 5, 5, Side::Buy),                // removes 10050
    });
    EXPECT_EQ(book.bestBid(), std::optional<Price>{9900});
    EXPECT_EQ(book.bestAsk(), std::optional<Price>{10100});
    EXPECT_EQ(book.spread(), std::optional<Price>{200});
    ASSERT_TRUE(book.midprice().has_value());
    EXPECT_DOUBLE_EQ(book.midprice().value(), 10000.0);
}

// Replaying into a book that already has orders works on top of them.
TEST_F(ReplayEngineTest, ReplayIntoPrepopulatedBook) {
    ASSERT_TRUE(book.submitOrder(makeOrder(1, 10100, 5, Side::Sell)).orderAccepted);
    ASSERT_TRUE(book.submitOrder(makeOrder(2, 9900, 5, Side::Buy)).orderAccepted);
    const ReplayResult r = replay({
        submitLimit(0, 3, 10100, 2, Side::Buy),          // hits existing 1
        modifyEvent(1, 2, 9950, 5),                      // modifies existing 2
        cancelEvent(2, 1),                               // cancels existing 1
        submitLimit(3, 1, 10000, 5, Side::Sell),         // id 1 reusable now
    });
    EXPECT_EQ(r.eventsAccepted, 4u);
    expectTrades(r.trades, {{1, 3, 10100, 2, Side::Buy}});
    const BookState state = captureAndDrain(book);
    expectTrades(state.restingAsks, {{1, kDrainBuyId, 10000, 5, Side::Buy}});
    expectTrades(state.restingBids, {{2, kDrainSellId, 9950, 5, Side::Sell}});
}

// Rejected events must not leave anything behind that breaks later events.
TEST_F(ReplayEngineTest, RejectedEventsDoNotCorruptLaterOperations) {
    const ReplayResult r = replay({
        submitLimit(0, 1, 9900, 5, Side::Buy),
        submitLimit(1, 1, 10100, 5, Side::Sell),         // duplicate: rejected
        modifyEvent(2, 1, 0, 5),                         // bad price: rejected
        modifyEvent(3, 1, 9900, -1),                     // bad qty: rejected
        submitLimit(4, 2, 0, 5, Side::Sell),             // bad price: rejected
        makeEvent(5, static_cast<EventType>(4), makeOrder(1, 9900, 5, Side::Sell)),
        submitLimit(6, 2, 9900, 3, Side::Sell),          // trades with 1
        cancelEvent(7, 1),                               // 1 still has 2 left
    });
    EXPECT_EQ(r.eventsProcessed, 8u);
    EXPECT_EQ(r.eventsAccepted, 3u);
    expectTrades(r.trades, {{1, 2, 9900, 3, Side::Sell}});
    expectEmptyBook(book);
}

// The same ReplayEngine object can be reused; it keeps no state between runs.
TEST(ReplayEngineReuse, EngineCanBeReusedAcrossBooks) {
    const std::vector<Event> events = seededStream(5, 300);
    ReplayEngine engine;
    OrderBook first;
    OrderBook second;
    const ReplayResult a = engine.replay(first, events);
    const ReplayResult b = engine.replay(second, events);
    EXPECT_EQ(a.eventsProcessed, b.eventsProcessed);
    EXPECT_EQ(a.eventsAccepted, b.eventsAccepted);
    expectSameTrades(a.trades, b.trades);
}

// ===========================================================================
// 5. Determinism
//
// Each book is constructed fresh (never copied: the order index holds list
// iterators, so a copy would point into the original's lists).
// ===========================================================================

namespace {

void expectDeterministic(const std::vector<Event>& events, int repetitions) {
    OrderBook referenceBook;
    ReplayEngine referenceEngine;
    const ReplayResult reference = referenceEngine.replay(referenceBook, events);
    const BookState referenceState = captureAndDrain(referenceBook);

    for (int rep = 0; rep < repetitions; ++rep) {
        SCOPED_TRACE(::testing::Message() << "repetition " << rep);
        OrderBook book;
        ReplayEngine engine;
        const ReplayResult r = engine.replay(book, events);
        EXPECT_EQ(r.streamValidity, reference.streamValidity);
        EXPECT_EQ(r.eventsProcessed, reference.eventsProcessed);
        EXPECT_EQ(r.eventsAccepted, reference.eventsAccepted);
        expectSameTrades(r.trades, reference.trades);
        expectSameState(captureAndDrain(book), referenceState);
    }
}

}  // namespace

TEST(ReplayDeterminism, ScriptedStreamIsDeterministic) {
    const std::vector<Event> events = {
        submitLimit(0, 1, 9900, 5, Side::Buy),
        submitLimit(1, 2, 10100, 5, Side::Sell),
        submitLimit(2, 3, 10100, 7, Side::Sell),
        submitMarket(3, 4, 6, Side::Buy),
        modifyEvent(4, 1, 10100, 9),
        cancelEvent(5, 3),
        submitLimit(6, 5, 9800, 4, Side::Sell),
    };
    expectDeterministic(events, 5);
}

// Larger seeded mixed streams, several seeds, each replayed repeatedly.
TEST(ReplayDeterminism, SeededLargeStreamsAreDeterministic) {
    for (std::uint64_t seed : std::vector<std::uint64_t>{1, 2026, 987654321}) {
        SCOPED_TRACE(::testing::Message() << "seed " << seed);
        const std::vector<Event> events = seededStream(seed, 2000);

        OrderBook probe;
        ReplayEngine engine;
        const ReplayResult r = engine.replay(probe, events);
        ASSERT_TRUE(r.streamValidity);
        EXPECT_EQ(r.eventsProcessed, events.size());
        EXPECT_GT(r.trades.size(), 0u) << "stream never traded; not exercising matching";
        EXPECT_LT(r.eventsAccepted, r.eventsProcessed) << "stream has no rejected events";

        expectDeterministic(events, 3);
    }
}
