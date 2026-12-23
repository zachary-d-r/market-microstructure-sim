// Tests for the extended EventGenerator: GeneratedWorkload (initialEvents +
// measuredEvents), passive buy/sell pricing, side-preserving modifications,
// initial book population, and state-dependent event selection driven by
// targetDepth.
//
// Everything goes through the public interface (GeneratorConfig,
// EventGenerator::generateEvents). The generator's internal depth is not
// visible, so it is reconstructed by replaying the workload, event by event,
// into an independent reference OrderBook and reading activeOrderCount()
// before each event. The generator keeps its active-order set in step with
// its own internal OrderBook, so that count is the depth it sampled from.
//
// Random values: as in test_event_generator.cpp, no test hard-codes what a
// seed produces (std:: distributions differ between libc++ and libstdc++).
// Tests check properties, and the few frequency checks use large samples
// with tolerances of several standard deviations so they hold on any
// conforming standard library.
//
// Regime probabilities checked below are the ones in event_generator.cpp
// (category order: limit, cancel, market, modify):
//   below target  (depth / target <  0.8): 80 / 5  / 5  / 10
//   within target (0.8 <= ratio <= 1.2):   45 / 30 / 15 / 10
//   above target  (ratio >  1.2):          20 / 45 / 25 / 10

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "event_generator.hpp"
#include "optimized_order_book.hpp"
#include "order_book.hpp"
#include "replay_engine.hpp"
#include "types.hpp"

namespace {

GeneratorConfig passiveConfig(std::uint32_t seed, std::uint64_t events) {
    GeneratorConfig config;
    config.seed = seed;
    config.events = events;
    config.passivePricing = true;
    return config;
}

GeneratedWorkload generate(const GeneratorConfig& config) {
    EventGenerator generator(config);
    return generator.generateEvents();
}

// Both phases in replay order.
std::vector<Event> allEvents(const GeneratedWorkload& workload) {
    std::vector<Event> events = workload.initialEvents;
    events.insert(events.end(), workload.measuredEvents.begin(), workload.measuredEvents.end());
    return events;
}

bool isLimitSubmit(const Event& event) {
    return event.eventType == EventType::Submit && event.order.orderType == OrderType::Limit;
}

bool isMarketSubmit(const Event& event) {
    return event.eventType == EventType::Submit && event.order.orderType == OrderType::Market;
}

bool sameEvent(const Event& a, const Event& b) {
    return a.sequenceNumber == b.sequenceNumber && a.eventType == b.eventType && a.order.id == b.order.id &&
           a.order.price == b.order.price && a.order.quantity == b.order.quantity && a.order.side == b.order.side &&
           a.order.orderType == b.order.orderType;
}

bool sameEvents(const std::vector<Event>& a, const std::vector<Event>& b) {
    if (a.size() != b.size()) { return false; }
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (!sameEvent(a[i], b[i])) { return false; }
    }
    return true;
}

// The four generator categories, in the generator's order.
enum class Category { Limit = 0, Cancel = 1, Market = 2, Modify = 3 };

Category categoryOf(const Event& event) {
    if (event.eventType == EventType::Cancel) { return Category::Cancel; }
    if (event.eventType == EventType::Modify) { return Category::Modify; }
    return event.order.orderType == OrderType::Market ? Category::Market : Category::Limit;
}

// Per-depth tallies of which category the generator chose, where depth is the
// resting-order count immediately before the event.
struct CategoryCounts {
    std::uint64_t total = 0;
    std::uint64_t limit = 0;
    std::uint64_t cancel = 0;
    std::uint64_t market = 0;
    std::uint64_t modify = 0;

    void add(Category category) {
        ++total;
        switch (category) {
            case Category::Limit: ++limit; break;
            case Category::Cancel: ++cancel; break;
            case Category::Market: ++market; break;
            case Category::Modify: ++modify; break;
        }
    }
    void add(const CategoryCounts& other) {
        total += other.total;
        limit += other.limit;
        cancel += other.cancel;
        market += other.market;
        modify += other.modify;
    }
    double share(std::uint64_t count) const {
        return total == 0 ? 0.0 : static_cast<double>(count) / static_cast<double>(total);
    }
};

// Replays the whole workload into a reference book and tallies measured
// events by the depth seen just before them. Also asserts every event is
// accepted, since the generator itself throws on a rejected event.
std::map<std::size_t, CategoryCounts> categoriesByDepth(const GeneratedWorkload& workload) {
    OrderBook book;
    ReplayEngine engine;
    for (const Event& event : workload.initialEvents) {
        const OrderResult result = engine.processEvent(book, event);
        EXPECT_TRUE(result.orderAccepted);
    }
    std::map<std::size_t, CategoryCounts> byDepth;
    for (const Event& event : workload.measuredEvents) {
        const std::size_t depth = book.activeOrderCount();
        byDepth[depth].add(categoryOf(event));
        const OrderResult result = engine.processEvent(book, event);
        EXPECT_TRUE(result.orderAccepted) << "seq " << event.sequenceNumber;
    }
    return byDepth;
}

CategoryCounts sumDepths(const std::map<std::size_t, CategoryCounts>& byDepth, std::size_t from, std::size_t to) {
    CategoryCounts sum;
    for (const std::pair<const std::size_t, CategoryCounts>& entry : byDepth) {
        if (entry.first >= from && entry.first <= to) { sum.add(entry.second); }
    }
    return sum;
}

struct Shares {
    double limit;
    double cancel;
    double market;
    double modify;
};

const Shares kBelow{0.80, 0.05, 0.05, 0.10};
const Shares kWithin{0.45, 0.30, 0.15, 0.10};
const Shares kAbove{0.20, 0.45, 0.25, 0.10};

// Every category's share within `tolerance` of the expected regime.
void expectRegime(const CategoryCounts& counts, const Shares& expected, double tolerance, const std::string& label) {
    ASSERT_GE(counts.total, 800u) << label << ": too few samples for a frequency check";
    EXPECT_NEAR(counts.share(counts.limit), expected.limit, tolerance) << label << " limit";
    EXPECT_NEAR(counts.share(counts.cancel), expected.cancel, tolerance) << label << " cancel";
    EXPECT_NEAR(counts.share(counts.market), expected.market, tolerance) << label << " market";
    EXPECT_NEAR(counts.share(counts.modify), expected.modify, tolerance) << label << " modify";
}

// A deep, feedback-driven, passive workload used by several tests.
GeneratorConfig feedbackConfig(std::uint32_t seed, std::size_t target, std::uint64_t events) {
    GeneratorConfig config = passiveConfig(seed, events);
    config.targetDepth = target;
    return config;
}

}  // namespace

// ===========================================================================
// 1. Config validation for the new fields
// ===========================================================================

// Passive pricing is only "passive" if no buy price can reach a sell price.
TEST(EventGeneratorExtendedConfigTest, OverlappingBuyAndSellRangesThrow) {
    GeneratorConfig config = passiveConfig(1, 10);
    config.maxBuyPrice = 10'001;
    config.minSellPrice = 10'001;
    EXPECT_THROW(EventGenerator generator(config), std::invalid_argument);
}

TEST(EventGeneratorExtendedConfigTest, AdjacentBuyAndSellRangesAreAccepted) {
    GeneratorConfig config = passiveConfig(1, 10);
    config.maxBuyPrice = 10'000;
    config.minSellPrice = 10'001;
    EXPECT_NO_THROW(EventGenerator generator(config));
}

TEST(EventGeneratorExtendedConfigTest, InvalidPassiveRangesThrow) {
    GeneratorConfig zeroBuy = passiveConfig(1, 10);
    zeroBuy.minBuyPrice = 0;
    EXPECT_THROW(EventGenerator generator(zeroBuy), std::invalid_argument);

    GeneratorConfig invertedBuy = passiveConfig(1, 10);
    invertedBuy.minBuyPrice = 9'990;
    invertedBuy.maxBuyPrice = 9'980;
    EXPECT_THROW(EventGenerator generator(invertedBuy), std::invalid_argument);

    GeneratorConfig zeroSell = passiveConfig(1, 10);
    zeroSell.minSellPrice = 0;
    EXPECT_THROW(EventGenerator generator(zeroSell), std::invalid_argument);

    GeneratorConfig invertedSell = passiveConfig(1, 10);
    invertedSell.minSellPrice = 10'050;
    invertedSell.maxSellPrice = 10'040;
    EXPECT_THROW(EventGenerator generator(invertedSell), std::invalid_argument);
}

// Without passive pricing a population could cross itself and trade, so the
// generator refuses an initial depth unless passive pricing is on.
TEST(EventGeneratorExtendedConfigTest, InitialDepthRequiresPassivePricing) {
    GeneratorConfig config;
    config.events = 10;
    config.initialDepth = 5;
    config.passivePricing = false;
    EXPECT_THROW(EventGenerator generator(config), std::invalid_argument);

    config.passivePricing = true;
    EXPECT_NO_THROW(EventGenerator generator(config));
}

// ===========================================================================
// 2. GeneratedWorkload shape
// ===========================================================================

TEST(EventGeneratorWorkloadTest, DefaultConfigHasNoInitialPhase) {
    GeneratorConfig config;
    config.events = 1'000;
    const GeneratedWorkload workload = generate(config);
    EXPECT_TRUE(workload.initialEvents.empty());
    EXPECT_EQ(workload.measuredEvents.size(), 1'000u);
}

// `events` counts measured events only; the population is extra.
TEST(EventGeneratorWorkloadTest, PhaseSizesMatchConfig) {
    GeneratorConfig config = passiveConfig(3, 2'000);
    config.initialDepth = 300;
    const GeneratedWorkload workload = generate(config);
    EXPECT_EQ(workload.initialEvents.size(), 300u);
    EXPECT_EQ(workload.measuredEvents.size(), 2'000u);
}

TEST(EventGeneratorWorkloadTest, ZeroMeasuredEventsStillPopulates) {
    GeneratorConfig config = passiveConfig(3, 0);
    config.initialDepth = 25;
    const GeneratedWorkload workload = generate(config);
    EXPECT_EQ(workload.initialEvents.size(), 25u);
    EXPECT_TRUE(workload.measuredEvents.empty());
}

// ===========================================================================
// 3. Passive pricing
// ===========================================================================

// Every limit price (submissions in both phases) comes from its own side's
// range, and market orders keep price 0.
TEST(EventGeneratorPassivePricingTest, LimitPricesComeFromTheirSidesRange) {
    GeneratorConfig config = passiveConfig(21, 50'000);
    config.minBuyPrice = 9'950;
    config.maxBuyPrice = 9'990;
    config.minSellPrice = 10'010;
    config.maxSellPrice = 10'060;
    config.initialDepth = 200;
    const std::vector<Event> events = allEvents(generate(config));

    std::uint64_t buys = 0;
    std::uint64_t sells = 0;
    for (const Event& event : events) {
        if (isLimitSubmit(event)) {
            if (event.order.side == Side::Buy) {
                ++buys;
                ASSERT_GE(event.order.price, config.minBuyPrice) << "seq " << event.sequenceNumber;
                ASSERT_LE(event.order.price, config.maxBuyPrice) << "seq " << event.sequenceNumber;
            } else {
                ++sells;
                ASSERT_GE(event.order.price, config.minSellPrice) << "seq " << event.sequenceNumber;
                ASSERT_LE(event.order.price, config.maxSellPrice) << "seq " << event.sequenceNumber;
            }
        } else if (isMarketSubmit(event)) {
            ASSERT_EQ(event.order.price, 0) << "seq " << event.sequenceNumber;
        }
    }
    EXPECT_GT(buys, 0u);
    EXPECT_GT(sells, 0u);
}

// Both ends of each passive range are reachable (the ranges are inclusive).
TEST(EventGeneratorPassivePricingTest, RangeEndpointsAreReachable) {
    GeneratorConfig config = passiveConfig(5, 20'000);
    config.minBuyPrice = 100;
    config.maxBuyPrice = 102;
    config.minSellPrice = 103;
    config.maxSellPrice = 105;
    const std::vector<Event> events = generate(config).measuredEvents;
    std::unordered_set<Price> seen;
    for (const Event& event : events) {
        if (isLimitSubmit(event)) { seen.insert(event.order.price); }
    }
    for (Price price = 100; price <= 105; ++price) {
        EXPECT_EQ(seen.count(price), 1u) << "price " << price << " never generated";
    }
}

// With passive pricing a limit order can never cross, so every trade must come
// from a market order and the book can never be locked or crossed.
TEST(EventGeneratorPassivePricingTest, OnlyMarketOrdersTradeAndBookNeverCrosses) {
    GeneratorConfig config = passiveConfig(8, 50'000);
    config.initialDepth = 100;
    config.targetDepth = 100;
    const std::vector<Event> events = allEvents(generate(config));

    OrderBook book;
    ReplayEngine engine;
    std::uint64_t marketTrades = 0;
    for (const Event& event : events) {
        const OrderResult result = engine.processEvent(book, event);
        ASSERT_TRUE(result.orderAccepted) << "seq " << event.sequenceNumber;
        if (!isMarketSubmit(event)) {
            ASSERT_TRUE(result.trades.empty()) << "non-market event traded at seq " << event.sequenceNumber;
        }
        marketTrades += static_cast<std::uint64_t>(result.trades.size());
        const std::optional<Price> bid = book.bestBid();
        const std::optional<Price> ask = book.bestAsk();
        if (bid.has_value() && ask.has_value()) {
            ASSERT_LT(bid.value(), ask.value()) << "crossed after seq " << event.sequenceNumber;
        }
    }
    EXPECT_GT(marketTrades, 0u);
}

// Passive pricing off: limit and modify prices still use [minPrice, maxPrice]
// regardless of side (the original behaviour).
TEST(EventGeneratorPassivePricingTest, DisabledPassivePricingUsesSharedRange) {
    GeneratorConfig config;
    config.seed = 13;
    config.events = 30'000;
    config.minPrice = 500;
    config.maxPrice = 520;
    const std::vector<Event> events = generate(config).measuredEvents;
    bool buyAboveSellRange = false;
    for (const Event& event : events) {
        if (isLimitSubmit(event) || event.eventType == EventType::Modify) {
            ASSERT_GE(event.order.price, 500);
            ASSERT_LE(event.order.price, 520);
        }
        if (isLimitSubmit(event) && event.order.side == Side::Buy && event.order.price == 520) {
            buyAboveSellRange = true;
        }
    }
    EXPECT_TRUE(buyAboveSellRange) << "buys should be able to take the top of the shared range";
}

// ===========================================================================
// 4. Side-preserving modifications
// ===========================================================================

// A modify's new price must come from the range of the side the order was
// submitted on. The side is taken from the original submission event, not
// from the generator.
TEST(EventGeneratorModificationTest, ModifyPriceComesFromTheOrdersOwnSide) {
    GeneratorConfig config = passiveConfig(31, 60'000);
    config.minBuyPrice = 9'900;
    config.maxBuyPrice = 9'949;
    config.minSellPrice = 10'051;
    config.maxSellPrice = 10'100;
    config.initialDepth = 150;
    config.targetDepth = 150;
    const std::vector<Event> events = allEvents(generate(config));

    std::unordered_map<OrderId, Side> submittedSide;
    std::uint64_t buyModifies = 0;
    std::uint64_t sellModifies = 0;
    for (const Event& event : events) {
        if (event.eventType == EventType::Submit) {
            submittedSide[event.order.id] = event.order.side;
        } else if (event.eventType == EventType::Modify) {
            const std::unordered_map<OrderId, Side>::const_iterator it = submittedSide.find(event.order.id);
            ASSERT_NE(it, submittedSide.end()) << "modify of unknown id " << event.order.id;
            if (it->second == Side::Buy) {
                ++buyModifies;
                ASSERT_GE(event.order.price, config.minBuyPrice) << "seq " << event.sequenceNumber;
                ASSERT_LE(event.order.price, config.maxBuyPrice) << "seq " << event.sequenceNumber;
            } else {
                ++sellModifies;
                ASSERT_GE(event.order.price, config.minSellPrice) << "seq " << event.sequenceNumber;
                ASSERT_LE(event.order.price, config.maxSellPrice) << "seq " << event.sequenceNumber;
            }
            ASSERT_GE(event.order.quantity, config.minQuantity);
            ASSERT_LE(event.order.quantity, config.maxQuantity);
        }
    }
    EXPECT_GT(buyModifies, 100u);
    EXPECT_GT(sellModifies, 100u);
}

// After every modify the order still rests on its original side, and it never
// trades (a passive reprice cannot cross).
TEST(EventGeneratorModificationTest, ModifiedOrdersStayOnTheirSideAndDoNotTrade) {
    GeneratorConfig config = passiveConfig(32, 40'000);
    config.initialDepth = 80;
    config.targetDepth = 80;
    const std::vector<Event> events = allEvents(generate(config));

    OrderBook book;
    ReplayEngine engine;
    std::unordered_map<OrderId, Side> submittedSide;
    std::uint64_t modifies = 0;
    for (const Event& event : events) {
        if (event.eventType == EventType::Submit) { submittedSide[event.order.id] = event.order.side; }
        if (event.eventType == EventType::Modify) {
            ASSERT_TRUE(book.containsOrder(event.order.id)) << "modify of non-resting id at seq "
                                                            << event.sequenceNumber;
        }
        const OrderResult result = engine.processEvent(book, event);
        ASSERT_TRUE(result.orderAccepted) << "seq " << event.sequenceNumber;
        if (event.eventType == EventType::Modify) {
            ++modifies;
            ASSERT_TRUE(result.trades.empty()) << "seq " << event.sequenceNumber;
            ASSERT_TRUE(book.containsOrder(event.order.id));
            const std::optional<Side> side = book.getOrderSide(event.order.id);
            ASSERT_TRUE(side.has_value());
            ASSERT_EQ(side.value(), submittedSide.at(event.order.id)) << "seq " << event.sequenceNumber;
        }
    }
    EXPECT_GT(modifies, 0u);
}

// ===========================================================================
// 5. Initial population
// ===========================================================================

// The population must leave exactly initialDepth resting orders, every one an
// accepted limit submission that did not trade.
TEST(EventGeneratorInitialPopulationTest, ProducesExactDepthWithoutExecutions) {
    const std::vector<std::size_t> depths = {1, 2, 10, 500, 5'000};
    for (std::size_t depth : depths) {
        GeneratorConfig config = passiveConfig(40, 100);
        config.initialDepth = depth;
        const GeneratedWorkload workload = generate(config);
        ASSERT_EQ(workload.initialEvents.size(), depth);

        OrderBook book;
        ReplayEngine engine;
        for (const Event& event : workload.initialEvents) {
            ASSERT_TRUE(isLimitSubmit(event)) << "depth " << depth << " seq " << event.sequenceNumber;
            const OrderResult result = engine.processEvent(book, event);
            ASSERT_TRUE(result.orderAccepted) << "depth " << depth << " seq " << event.sequenceNumber;
            ASSERT_TRUE(result.trades.empty()) << "depth " << depth << " seq " << event.sequenceNumber;
        }
        EXPECT_EQ(book.activeOrderCount(), depth);
    }
}

// Even with single-tick ranges (every buy at one price, every sell at the
// next) the population rests in full: same-price orders queue, never trade.
TEST(EventGeneratorInitialPopulationTest, SingleTickRangesStillRestInFull) {
    GeneratorConfig config = passiveConfig(41, 0);
    config.minBuyPrice = 100;
    config.maxBuyPrice = 100;
    config.minSellPrice = 101;
    config.maxSellPrice = 101;
    config.initialDepth = 400;
    const GeneratedWorkload workload = generate(config);

    OrderBook book;
    ReplayEngine engine;
    for (const Event& event : workload.initialEvents) {
        const OrderResult result = engine.processEvent(book, event);
        ASSERT_TRUE(result.orderAccepted);
        ASSERT_TRUE(result.trades.empty());
    }
    EXPECT_EQ(book.activeOrderCount(), 400u);
    EXPECT_LE(book.priceLevelCount(), 2u);
}

// The measured stream assumes the populated book: its cancels and modifies may
// target population orders, and replaying both phases is fully accepted.
TEST(EventGeneratorInitialPopulationTest, MeasuredEventsBuildOnThePopulatedBook) {
    GeneratorConfig config = passiveConfig(42, 20'000);
    config.initialDepth = 300;
    config.targetDepth = 300;
    const GeneratedWorkload workload = generate(config);

    std::unordered_set<OrderId> populationIds;
    for (const Event& event : workload.initialEvents) { populationIds.insert(event.order.id); }

    OrderBook book;
    ReplayEngine engine;
    for (const Event& event : workload.initialEvents) { engine.processEvent(book, event); }
    std::uint64_t touchesPopulation = 0;
    for (const Event& event : workload.measuredEvents) {
        if (event.eventType != EventType::Submit) {
            ASSERT_TRUE(book.containsOrder(event.order.id)) << "seq " << event.sequenceNumber;
            touchesPopulation += populationIds.count(event.order.id);
        }
        const OrderResult result = engine.processEvent(book, event);
        ASSERT_TRUE(result.orderAccepted) << "seq " << event.sequenceNumber;
    }
    EXPECT_GT(touchesPopulation, 0u);
}

// ===========================================================================
// 6. Sequence numbers and ids across phases
// ===========================================================================

// Sequence numbers run on from the population into the measured stream with
// no gap or repeat.
TEST(EventGeneratorSequenceTest, SequenceNumbersAreContinuousAcrossPhases) {
    GeneratorConfig config = passiveConfig(50, 10'000);
    config.initialDepth = 250;
    const GeneratedWorkload workload = generate(config);
    const std::vector<Event> events = allEvents(workload);
    ASSERT_FALSE(events.empty());
    EXPECT_EQ(events.front().sequenceNumber, 1u);
    for (std::size_t i = 1; i < events.size(); ++i) {
        ASSERT_EQ(events[i].sequenceNumber, events[i - 1].sequenceNumber + 1) << "gap at index " << i;
    }
    EXPECT_EQ(workload.measuredEvents.front().sequenceNumber, workload.initialEvents.back().sequenceNumber + 1);
}

// Every submission (limit or market, either phase) gets a fresh id.
TEST(EventGeneratorSequenceTest, SubmissionIdsAreUniqueAcrossPhases) {
    GeneratorConfig config = passiveConfig(51, 30'000);
    config.initialDepth = 500;
    config.targetDepth = 500;
    const std::vector<Event> events = allEvents(generate(config));
    std::unordered_set<OrderId> ids;
    std::uint64_t submissions = 0;
    for (const Event& event : events) {
        if (event.eventType == EventType::Submit) {
            ++submissions;
            ASSERT_TRUE(ids.insert(event.order.id).second)
                << "id " << event.order.id << " reused at seq " << event.sequenceNumber;
        }
    }
    EXPECT_EQ(ids.size(), submissions);
}

// ===========================================================================
// 7. Determinism
// ===========================================================================

TEST(EventGeneratorExtendedDeterminismTest, IdenticalConfigsGiveIdenticalWorkloads) {
    GeneratorConfig config = passiveConfig(60, 30'000);
    config.initialDepth = 200;
    config.targetDepth = 250;
    const GeneratedWorkload a = generate(config);
    const GeneratedWorkload b = generate(config);
    EXPECT_TRUE(sameEvents(a.initialEvents, b.initialEvents));
    EXPECT_TRUE(sameEvents(a.measuredEvents, b.measuredEvents));
}

TEST(EventGeneratorExtendedDeterminismTest, DifferentSeedsGiveDifferentWorkloads) {
    GeneratorConfig config = passiveConfig(60, 5'000);
    config.initialDepth = 100;
    config.targetDepth = 100;
    GeneratorConfig other = config;
    other.seed = 61;
    const GeneratedWorkload a = generate(config);
    const GeneratedWorkload b = generate(other);
    EXPECT_FALSE(sameEvents(a.initialEvents, b.initialEvents));
    EXPECT_FALSE(sameEvents(a.measuredEvents, b.measuredEvents));
}

// targetDepth must actually feed event selection.
TEST(EventGeneratorExtendedDeterminismTest, TargetDepthChangesTheStream) {
    const GeneratedWorkload a = generate(feedbackConfig(62, 50, 5'000));
    const GeneratedWorkload b = generate(feedbackConfig(62, 500, 5'000));
    EXPECT_FALSE(sameEvents(a.measuredEvents, b.measuredEvents));
}

// ===========================================================================
// 8. State-dependent event selection
// ===========================================================================

// An empty book always gets a limit submission, with feedback on or off.
TEST(EventGeneratorStateDependentTest, EmptyBookAlwaysGetsALimitSubmission) {
    const std::vector<std::size_t> targets = {0, 5, 50};
    for (std::size_t target : targets) {
        GeneratorConfig config = feedbackConfig(70, target, 40'000);
        config.marketWeight = 60;  // drains the book often when feedback is off
        config.limitWeight = 20;
        const GeneratedWorkload workload = generate(config);
        ASSERT_TRUE(isLimitSubmit(workload.measuredEvents.front())) << "target " << target;
        const std::map<std::size_t, CategoryCounts> byDepth = categoriesByDepth(workload);
        const std::map<std::size_t, CategoryCounts>::const_iterator empty = byDepth.find(0);
        ASSERT_NE(empty, byDepth.end()) << "target " << target << ": book never emptied";
        EXPECT_EQ(empty->second.limit, empty->second.total) << "target " << target;
    }
}

// targetDepth = 0 disables feedback: the configured weights apply at every
// depth. Zero weights mean the category never appears.
TEST(EventGeneratorStateDependentTest, DisabledFeedbackHonoursZeroWeights) {
    GeneratorConfig config = passiveConfig(71, 20'000);
    config.targetDepth = 0;
    config.limitWeight = 50;
    config.cancellationWeight = 50;
    config.modificationWeight = 0;
    config.marketWeight = 0;
    const std::vector<Event> events = generate(config).measuredEvents;
    for (const Event& event : events) {
        ASSERT_NE(event.eventType, EventType::Modify) << "seq " << event.sequenceNumber;
        ASSERT_FALSE(isMarketSubmit(event)) << "seq " << event.sequenceNumber;
    }
}

// targetDepth = 0: on a non-empty book the realised mix matches the weights
// (40/30/20/10 limit/cancel/market/modify), whatever the depth.
TEST(EventGeneratorStateDependentTest, DisabledFeedbackFollowsConfiguredWeights) {
    const GeneratedWorkload workload = generate(feedbackConfig(72, 0, 200'000));
    const std::map<std::size_t, CategoryCounts> byDepth = categoriesByDepth(workload);
    const CategoryCounts nonEmpty = sumDepths(byDepth, 1, static_cast<std::size_t>(-1));
    expectRegime(nonEmpty, Shares{0.40, 0.30, 0.20, 0.10}, 0.02, "non-empty book");
}

// targetDepth = T: depths below 0.8T, within [0.8T, 1.2T] and above 1.2T use
// the three regime distributions.
TEST(EventGeneratorStateDependentTest, EachRegimeUsesItsDistribution) {
    const GeneratedWorkload workload = generate(feedbackConfig(73, 20, 300'000));
    const std::map<std::size_t, CategoryCounts> byDepth = categoriesByDepth(workload);
    expectRegime(sumDepths(byDepth, 1, 15), kBelow, 0.03, "below (1..15)");
    expectRegime(sumDepths(byDepth, 16, 24), kWithin, 0.03, "within (16..24)");
    expectRegime(sumDepths(byDepth, 25, static_cast<std::size_t>(-1)), kAbove, 0.03, "above (25+)");
}

// Boundaries are inclusive on the "within" side: with T = 10, depth 8
// (ratio exactly 0.8) and depth 12 (exactly 1.2) are within target; 7 is
// below and 13 is above. Tolerance 0.06 still separates the regimes, whose
// cancel shares differ by at least 0.15.
TEST(EventGeneratorStateDependentTest, ThresholdBoundariesWithTargetTen) {
    const GeneratedWorkload workload = generate(feedbackConfig(74, 10, 400'000));
    const std::map<std::size_t, CategoryCounts> byDepth = categoriesByDepth(workload);
    expectRegime(sumDepths(byDepth, 7, 7), kBelow, 0.06, "depth 7");
    expectRegime(sumDepths(byDepth, 8, 8), kWithin, 0.06, "depth 8");
    expectRegime(sumDepths(byDepth, 12, 12), kWithin, 0.06, "depth 12");
    expectRegime(sumDepths(byDepth, 13, 13), kAbove, 0.06, "depth 13");
}

// Same boundaries for T = 5 (depth 4 = 0.8, depth 6 = 1.2).
TEST(EventGeneratorStateDependentTest, ThresholdBoundariesWithTargetFive) {
    const GeneratedWorkload workload = generate(feedbackConfig(75, 5, 400'000));
    const std::map<std::size_t, CategoryCounts> byDepth = categoriesByDepth(workload);
    expectRegime(sumDepths(byDepth, 3, 3), kBelow, 0.06, "depth 3");
    expectRegime(sumDepths(byDepth, 4, 4), kWithin, 0.06, "depth 4");
    expectRegime(sumDepths(byDepth, 6, 6), kWithin, 0.06, "depth 6");
    expectRegime(sumDepths(byDepth, 7, 7), kAbove, 0.06, "depth 7");
}

// With feedback on, the regime mix replaces the configured weights: even a
// workload configured with only limit orders produces cancels once the book
// is deep enough. This documents current behaviour (see the report).
TEST(EventGeneratorStateDependentTest, FeedbackReplacesConfiguredWeights) {
    GeneratorConfig config = feedbackConfig(76, 20, 20'000);
    config.limitWeight = 1;
    config.cancellationWeight = 0;
    config.modificationWeight = 0;
    config.marketWeight = 0;
    const std::vector<Event> events = generate(config).measuredEvents;
    std::uint64_t cancels = 0;
    for (const Event& event : events) { cancels += event.eventType == EventType::Cancel ? 1u : 0u; }
    EXPECT_GT(cancels, 0u);
}

// Feedback keeps the measured book near the target: after a burn-in, the
// mean depth stays within the "within" band [0.8T, 1.2T].
TEST(EventGeneratorStateDependentTest, FeedbackHoldsDepthNearTarget) {
    const std::vector<std::size_t> targets = {20, 200};
    for (std::size_t target : targets) {
        GeneratorConfig config = feedbackConfig(77, target, 100'000);
        config.initialDepth = target;
        const GeneratedWorkload workload = generate(config);
        OrderBook book;
        ReplayEngine engine;
        for (const Event& event : workload.initialEvents) { engine.processEvent(book, event); }
        double depthSum = 0.0;
        std::uint64_t samples = 0;
        for (std::size_t i = 0; i < workload.measuredEvents.size(); ++i) {
            engine.processEvent(book, workload.measuredEvents[i]);
            if (i >= workload.measuredEvents.size() / 2) {
                depthSum += static_cast<double>(book.activeOrderCount());
                ++samples;
            }
        }
        const double meanDepth = depthSum / static_cast<double>(samples);
        EXPECT_GE(meanDepth, 0.8 * static_cast<double>(target)) << "target " << target;
        EXPECT_LE(meanDepth, 1.2 * static_cast<double>(target)) << "target " << target;
    }
}

// ===========================================================================
// 9. Both storage implementations on generated workloads
// ===========================================================================

// With a sufficient pool, OrderBook and OptimizedOrderBook must give
// identical results event by event (acceptance and every trade field) and
// identical final books, across populated, feedback and plain workloads.
TEST(EventGeneratorDifferentialTest, BothBooksGiveIdenticalTradesAndFinalState) {
    std::vector<GeneratorConfig> configs;
    {
        GeneratorConfig plain;
        plain.seed = 80;
        plain.events = 30'000;
        configs.push_back(plain);
    }
    {
        GeneratorConfig populated = feedbackConfig(81, 300, 30'000);
        populated.initialDepth = 300;
        configs.push_back(populated);
    }
    {
        GeneratorConfig shallow = feedbackConfig(82, 4, 30'000);
        shallow.initialDepth = 4;
        shallow.minBuyPrice = 9'995;
        shallow.maxSellPrice = 10'005;
        configs.push_back(shallow);
    }
    {
        GeneratorConfig crossing = feedbackConfig(83, 50, 30'000);
        crossing.passivePricing = false;  // limits and modifies may cross and trade
        configs.push_back(crossing);
    }

    for (std::size_t c = 0; c < configs.size(); ++c) {
        const GeneratedWorkload workload = generate(configs[c]);
        const std::vector<Event> events = allEvents(workload);

        OrderBook standard;
        OptimizedOrderBook pooled(std::in_place, events.size());
        ReplayEngine engine;
        std::uint64_t trades = 0;
        for (const Event& event : events) {
            const OrderResult s = engine.processEvent(standard, event);
            const OrderResult p = engine.processEvent(pooled, event);
            ASSERT_EQ(s.orderAccepted, p.orderAccepted) << "config " << c << " seq " << event.sequenceNumber;
            ASSERT_EQ(s.trades.size(), p.trades.size()) << "config " << c << " seq " << event.sequenceNumber;
            for (std::size_t t = 0; t < s.trades.size(); ++t) {
                ASSERT_EQ(s.trades[t].makerOrderId, p.trades[t].makerOrderId) << "config " << c;
                ASSERT_EQ(s.trades[t].takerOrderId, p.trades[t].takerOrderId) << "config " << c;
                ASSERT_EQ(s.trades[t].price, p.trades[t].price) << "config " << c;
                ASSERT_EQ(s.trades[t].quantity, p.trades[t].quantity) << "config " << c;
                ASSERT_EQ(s.trades[t].takerSide, p.trades[t].takerSide) << "config " << c;
            }
            trades += static_cast<std::uint64_t>(s.trades.size());
        }
        EXPECT_GT(trades, 0u) << "config " << c;

        EXPECT_EQ(standard.activeOrderCount(), pooled.activeOrderCount()) << "config " << c;
        EXPECT_EQ(standard.priceLevelCount(), pooled.priceLevelCount()) << "config " << c;
        EXPECT_EQ(standard.bestBid(), pooled.bestBid()) << "config " << c;
        EXPECT_EQ(standard.bestAsk(), pooled.bestAsk()) << "config " << c;
        for (const Event& event : events) {
            if (event.eventType != EventType::Submit) { continue; }
            ASSERT_EQ(standard.containsOrder(event.order.id), pooled.containsOrder(event.order.id))
                << "config " << c << " id " << event.order.id;
            ASSERT_EQ(standard.getOrderSide(event.order.id), pooled.getOrderSide(event.order.id))
                << "config " << c << " id " << event.order.id;
        }
    }
}
