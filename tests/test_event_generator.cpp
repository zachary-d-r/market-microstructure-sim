// Unit tests for EventGenerator.
//
// EventGenerator(GeneratorConfig) validates its config, then generateEvents()
// returns a GeneratedWorkload whose measuredEvents holds config.events events
// built with a seeded std::mt19937. These tests use the default config
// (initialDepth 0, no passive pricing, no depth feedback), so initialEvents is
// empty; the extended features are tested in test_event_generator_workload.cpp. Internally it
// keeps its own OrderBook and ActiveOrderSet so cancels and modifies only ever
// target resting orders.
//
// Everything here goes through the public interface. The generator's private
// helpers and active set are not visible, so empty-book handling and "cancel /
// modify target a resting order" are checked by replaying the stream into an
// independent reference OrderBook, event by event, and inspecting that book
// (containsOrder, bestBid, bestAsk) before each event.
//
// Random values: tests never hard-code what a given seed produces
// (std::uniform_int_distribution and friends are implementation-defined, so
// libc++ on macOS and libstdc++ on Linux differ). They check properties only.
// They also never assume realized event proportions equal the configured
// weights, because an empty book forces a limit submission.

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <random>
#include <stdexcept>
#include <string>
#include <unordered_set>
#include <vector>

#include "event_generator.hpp"
#include "order_book.hpp"
#include "replay_engine.hpp"
#include "types.hpp"

namespace {

// A small workload with the default weights and bounds.
GeneratorConfig makeConfig(std::uint32_t seed, std::uint64_t events) {
    GeneratorConfig config;
    config.seed = seed;
    config.events = events;
    return config;
}

std::vector<Event> generate(const GeneratorConfig& config) {
    EventGenerator generator(config);
    return generator.generateEvents().measuredEvents;
}

bool isLimitSubmit(const Event& event) {
    return event.eventType == EventType::Submit && event.order.orderType == OrderType::Limit;
}

bool isMarketSubmit(const Event& event) {
    return event.eventType == EventType::Submit && event.order.orderType == OrderType::Market;
}

bool sameEvent(const Event& a, const Event& b) {
    return a.sequenceNumber == b.sequenceNumber && a.eventType == b.eventType &&
           a.order.id == b.order.id && a.order.price == b.order.price &&
           a.order.quantity == b.order.quantity && a.order.side == b.order.side &&
           a.order.orderType == b.order.orderType;
}

std::string describe(const Event& event, std::size_t index) {
    return "event #" + std::to_string(index) + " (seq " + std::to_string(event.sequenceNumber) +
           ", type " + std::to_string(static_cast<int>(event.eventType)) + ", orderType " +
           std::to_string(static_cast<int>(event.order.orderType)) + ", id " +
           std::to_string(event.order.id) + ")";
}

// What happened while replaying a stream into the reference book.
struct ReferenceStats {
    std::size_t limitSubmits = 0;
    std::size_t marketSubmits = 0;
    std::size_t cancels = 0;
    std::size_t modifies = 0;
    std::size_t rejected = 0;           // events the reference book refused
    std::size_t emptyBookEvents = 0;    // events generated while nothing rested
    std::size_t badEmptyBookEvents = 0; // ...that were not a limit submit
    std::size_t staleReferences = 0;    // cancel/modify of an id not resting
    std::size_t trades = 0;
    std::size_t fullFills = 0;          // trades that removed the maker
    std::size_t partialFills = 0;       // trades that left the maker resting
    std::size_t emptyStateMismatches = 0; // tracked set vs bestBid/bestAsk disagree
};

// Replays `events` one at a time into a fresh OrderBook and checks, before
// each event, the empty-book and resting-reference rules. Failures are
// recorded with ADD_FAILURE (first few only) and counted in the stats.
ReferenceStats replayAgainstReference(const std::vector<Event>& events) {
    ReferenceStats stats;
    OrderBook book;
    ReplayEngine engine;
    std::unordered_set<OrderId> resting;
    int reported = 0;
    const int maxReports = 5;

    for (std::size_t i = 0; i < events.size(); ++i) {
        const Event& event = events[i];

        const bool bookEmpty = !book.bestBid().has_value() && !book.bestAsk().has_value();
        if (bookEmpty != resting.empty()) {
            ++stats.emptyStateMismatches;
        }

        if (bookEmpty) {
            ++stats.emptyBookEvents;
            if (!isLimitSubmit(event)) {
                ++stats.badEmptyBookEvents;
                if (reported++ < maxReports) {
                    ADD_FAILURE() << describe(event, i)
                                  << " was generated while the book was empty; expected a limit submit";
                }
            }
        }

        if (event.eventType == EventType::Cancel || event.eventType == EventType::Modify) {
            if (!book.containsOrder(event.order.id)) {
                ++stats.staleReferences;
                if (reported++ < maxReports) {
                    ADD_FAILURE() << describe(event, i) << " references an order that is not resting";
                }
            }
        }

        if (isLimitSubmit(event)) { ++stats.limitSubmits; }
        if (isMarketSubmit(event)) { ++stats.marketSubmits; }
        if (event.eventType == EventType::Cancel) { ++stats.cancels; }
        if (event.eventType == EventType::Modify) { ++stats.modifies; }

        const OrderResult result = engine.processEvent(book, event);
        if (!result.orderAccepted) {
            ++stats.rejected;
            if (reported++ < maxReports) {
                ADD_FAILURE() << describe(event, i) << " was rejected by a fresh reference book";
            }
            continue;
        }

        // Keep the tracked resting set in step with the book.
        if (book.containsOrder(event.order.id)) {
            resting.insert(event.order.id);
        } else {
            resting.erase(event.order.id);
        }
        for (const Trade& trade : result.trades) {
            ++stats.trades;
            if (book.containsOrder(trade.makerOrderId)) {
                ++stats.partialFills;
            } else {
                ++stats.fullFills;
                resting.erase(trade.makerOrderId);
            }
        }
    }
    return stats;
}

// Whole-stream replay through ReplayEngine::replay on a fresh book.
void expectFullyAccepted(const std::vector<Event>& events) {
    OrderBook book;
    ReplayEngine engine;
    const ReplayResult result = engine.replay(book, events);
    EXPECT_TRUE(result.streamValidity);
    EXPECT_EQ(result.eventsProcessed, static_cast<std::uint64_t>(events.size()));
    EXPECT_EQ(result.eventsAccepted, static_cast<std::uint64_t>(events.size()));
}

}  // namespace

// ===========================================================================
// 1. Configuration validation
// ===========================================================================

// The defaults are the documented starting point; they must be accepted.
TEST(EventGeneratorConfigTest, DefaultConfigIsAccepted) {
    const GeneratorConfig config;
    EXPECT_NO_THROW({ EventGenerator generator(config); });
}

// Prices are positive integer ticks; a zero minimum would let price 0 (the
// market-order sentinel) be drawn for a limit order.
TEST(EventGeneratorConfigTest, ZeroMinPriceThrowsInvalidArgument) {
    GeneratorConfig config;
    config.minPrice = 0;
    EXPECT_THROW({ EventGenerator generator(config); }, std::invalid_argument);
}

TEST(EventGeneratorConfigTest, NegativeMinPriceThrowsInvalidArgument) {
    GeneratorConfig config;
    config.minPrice = -5;
    EXPECT_THROW({ EventGenerator generator(config); }, std::invalid_argument);
}

// Zero or negative quantities would produce orders the book rejects.
TEST(EventGeneratorConfigTest, ZeroMinQuantityThrowsInvalidArgument) {
    GeneratorConfig config;
    config.minQuantity = 0;
    EXPECT_THROW({ EventGenerator generator(config); }, std::invalid_argument);
}

TEST(EventGeneratorConfigTest, NegativeMinQuantityThrowsInvalidArgument) {
    GeneratorConfig config;
    config.minQuantity = -1;
    EXPECT_THROW({ EventGenerator generator(config); }, std::invalid_argument);
}

// An inverted range is meaningless (and undefined for uniform_int_distribution).
TEST(EventGeneratorConfigTest, MaxPriceBelowMinPriceThrowsInvalidArgument) {
    GeneratorConfig config;
    config.minPrice = 100;
    config.maxPrice = 99;
    EXPECT_THROW({ EventGenerator generator(config); }, std::invalid_argument);
}

TEST(EventGeneratorConfigTest, MaxQuantityBelowMinQuantityThrowsInvalidArgument) {
    GeneratorConfig config;
    config.minQuantity = 10;
    config.maxQuantity = 9;
    EXPECT_THROW({ EventGenerator generator(config); }, std::invalid_argument);
}

// A one-value range is valid: every price / quantity is that value.
TEST(EventGeneratorConfigTest, MinEqualToMaxIsAcceptedAndPinsValues) {
    GeneratorConfig config = makeConfig(7, 500);
    config.minPrice = 100;
    config.maxPrice = 100;
    config.minQuantity = 3;
    config.maxQuantity = 3;
    std::vector<Event> events;
    ASSERT_NO_THROW(events = generate(config));
    ASSERT_EQ(events.size(), 500u);
    for (const Event& event : events) {
        if (isLimitSubmit(event) || event.eventType == EventType::Modify) {
            EXPECT_EQ(event.order.price, 100);
        }
        if (event.eventType != EventType::Cancel) {
            EXPECT_EQ(event.order.quantity, 3);
        }
    }
}

// buyProbability is a percentage.
TEST(EventGeneratorConfigTest, BuyProbabilityAbove100ThrowsInvalidArgument) {
    GeneratorConfig config;
    config.buyProbability = 101;
    EXPECT_THROW({ EventGenerator generator(config); }, std::invalid_argument);
    config.buyProbability = 255;
    EXPECT_THROW({ EventGenerator generator(config); }, std::invalid_argument);
}

// With no weight there is nothing to draw from.
TEST(EventGeneratorConfigTest, AllWeightsZeroThrowsInvalidArgument) {
    GeneratorConfig config;
    config.limitWeight = 0;
    config.cancellationWeight = 0;
    config.modificationWeight = 0;
    config.marketWeight = 0;
    EXPECT_THROW({ EventGenerator generator(config); }, std::invalid_argument);
}

// Turning off one event type is a legitimate workload, and that type must then
// never appear (limit is the exception: it is still forced on an empty book).
TEST(EventGeneratorConfigTest, ZeroMarketWeightIsAcceptedAndProducesNoMarketOrders) {
    GeneratorConfig config = makeConfig(11, 5'000);
    config.marketWeight = 0;
    std::vector<Event> events;
    ASSERT_NO_THROW(events = generate(config));
    const ReferenceStats stats = replayAgainstReference(events);
    EXPECT_EQ(stats.marketSubmits, 0u);
    EXPECT_GT(stats.cancels, 0u);
    EXPECT_GT(stats.modifies, 0u);
}

TEST(EventGeneratorConfigTest, ZeroCancellationWeightIsAcceptedAndProducesNoCancels) {
    GeneratorConfig config = makeConfig(12, 5'000);
    config.cancellationWeight = 0;
    std::vector<Event> events;
    ASSERT_NO_THROW(events = generate(config));
    const ReferenceStats stats = replayAgainstReference(events);
    EXPECT_EQ(stats.cancels, 0u);
    EXPECT_GT(stats.marketSubmits, 0u);
    EXPECT_GT(stats.modifies, 0u);
}

TEST(EventGeneratorConfigTest, ZeroModificationWeightIsAcceptedAndProducesNoModifies) {
    GeneratorConfig config = makeConfig(13, 5'000);
    config.modificationWeight = 0;
    std::vector<Event> events;
    ASSERT_NO_THROW(events = generate(config));
    const ReferenceStats stats = replayAgainstReference(events);
    EXPECT_EQ(stats.modifies, 0u);
    EXPECT_GT(stats.marketSubmits, 0u);
    EXPECT_GT(stats.cancels, 0u);
}

// With limitWeight 0 the only limit submissions are the forced ones, so every
// limit submit must happen on an empty book.
TEST(EventGeneratorConfigTest, ZeroLimitWeightOnlyProducesForcedLimitSubmits) {
    GeneratorConfig config = makeConfig(14, 5'000);
    config.limitWeight = 0;
    std::vector<Event> events;
    ASSERT_NO_THROW(events = generate(config));
    ASSERT_EQ(events.size(), 5'000u);

    OrderBook book;
    ReplayEngine engine;
    std::size_t limitSubmits = 0;
    for (std::size_t i = 0; i < events.size(); ++i) {
        const bool bookEmpty = !book.bestBid().has_value() && !book.bestAsk().has_value();
        if (isLimitSubmit(events[i])) {
            ++limitSubmits;
            EXPECT_TRUE(bookEmpty) << describe(events[i], i) << " is an unforced limit submit";
        }
        ASSERT_TRUE(engine.processEvent(book, events[i]).orderAccepted) << describe(events[i], i);
    }
    EXPECT_GT(limitSubmits, 1u);
}

// Probability boundaries: 0% buy means every submission is a sell, 100% means
// every submission is a buy.
TEST(EventGeneratorConfigTest, BuyProbabilityZeroGivesOnlySellSubmissions) {
    GeneratorConfig config = makeConfig(21, 2'000);
    config.buyProbability = 0;
    std::vector<Event> events;
    ASSERT_NO_THROW(events = generate(config));
    std::size_t submissions = 0;
    for (const Event& event : events) {
        if (event.eventType == EventType::Submit) {
            ++submissions;
            EXPECT_EQ(event.order.side, Side::Sell);
        }
    }
    EXPECT_GT(submissions, 0u);
    expectFullyAccepted(events);
}

TEST(EventGeneratorConfigTest, BuyProbabilityHundredGivesOnlyBuySubmissions) {
    GeneratorConfig config = makeConfig(22, 2'000);
    config.buyProbability = 100;
    std::vector<Event> events;
    ASSERT_NO_THROW(events = generate(config));
    std::size_t submissions = 0;
    for (const Event& event : events) {
        if (event.eventType == EventType::Submit) {
            ++submissions;
            EXPECT_EQ(event.order.side, Side::Buy);
        }
    }
    EXPECT_GT(submissions, 0u);
    expectFullyAccepted(events);
}

// ===========================================================================
// 2. Event generation
// ===========================================================================

// The caller asked for N events; exactly N must come back.
TEST(EventGeneratorGenerationTest, GeneratesExactlyConfiguredNumberOfEvents) {
    const std::vector<std::uint64_t> sizes = {1, 2, 3, 10, 1'000, 25'000};
    for (std::uint64_t size : sizes) {
        const std::vector<Event> events = generate(makeConfig(5, size));
        EXPECT_EQ(events.size(), static_cast<std::size_t>(size)) << "requested " << size;
    }
}

TEST(EventGeneratorGenerationTest, ZeroEventsProducesEmptyVector) {
    const std::vector<Event> events = generate(makeConfig(5, 0));
    EXPECT_TRUE(events.empty());
}

// ReplayEngine rejects a whole stream whose sequence numbers do not strictly
// increase, so this is required for the dataset to be usable.
TEST(EventGeneratorGenerationTest, SequenceNumbersAreStrictlyIncreasing) {
    const std::vector<Event> events = generate(makeConfig(31, 20'000));
    ASSERT_EQ(events.size(), 20'000u);
    for (std::size_t i = 1; i < events.size(); ++i) {
        ASSERT_GT(events[i].sequenceNumber, events[i - 1].sequenceNumber) << "at index " << i;
    }
}

// Every submission introduces a brand-new order id. Reusing one would collide
// with a resting order in the book.
TEST(EventGeneratorGenerationTest, SubmissionOrderIdsAreUniqueAndIncreasing) {
    const std::vector<Event> events = generate(makeConfig(32, 20'000));
    std::unordered_set<OrderId> seen;
    bool haveLast = false;
    OrderId last = 0;
    for (std::size_t i = 0; i < events.size(); ++i) {
        const Event& event = events[i];
        if (event.eventType != EventType::Submit) { continue; }
        EXPECT_TRUE(seen.insert(event.order.id).second) << "duplicate " << describe(event, i);
        if (haveLast) {
            EXPECT_GT(event.order.id, last) << describe(event, i);
        }
        last = event.order.id;
        haveLast = true;
    }
    EXPECT_GT(seen.size(), 0u);
}

// Limit (and modify) prices and all quantities stay inside the configured
// ranges, using a narrow, off-default range so a hard-coded default is caught.
TEST(EventGeneratorGenerationTest, PricesAndQuantitiesRespectConfiguredBounds) {
    GeneratorConfig config = makeConfig(33, 20'000);
    config.minPrice = 503;
    config.maxPrice = 517;
    config.minQuantity = 4;
    config.maxQuantity = 9;
    const std::vector<Event> events = generate(config);
    ASSERT_EQ(events.size(), 20'000u);

    bool sawMinPrice = false;
    bool sawMaxPrice = false;
    bool sawMinQuantity = false;
    bool sawMaxQuantity = false;
    for (std::size_t i = 0; i < events.size(); ++i) {
        const Event& event = events[i];
        if (isLimitSubmit(event) || event.eventType == EventType::Modify) {
            EXPECT_GE(event.order.price, 503) << describe(event, i);
            EXPECT_LE(event.order.price, 517) << describe(event, i);
            sawMinPrice = sawMinPrice || event.order.price == 503;
            sawMaxPrice = sawMaxPrice || event.order.price == 517;
        }
        if (event.eventType != EventType::Cancel) {
            EXPECT_GE(event.order.quantity, 4) << describe(event, i);
            EXPECT_LE(event.order.quantity, 9) << describe(event, i);
            sawMinQuantity = sawMinQuantity || event.order.quantity == 4;
            sawMaxQuantity = sawMaxQuantity || event.order.quantity == 9;
        }
    }
    // Bounds are inclusive: both ends must be reachable.
    EXPECT_TRUE(sawMinPrice);
    EXPECT_TRUE(sawMaxPrice);
    EXPECT_TRUE(sawMinQuantity);
    EXPECT_TRUE(sawMaxQuantity);
}

// Price 0 is the market-order convention used across the project.
TEST(EventGeneratorGenerationTest, MarketOrdersHavePriceZero) {
    const std::vector<Event> events = generate(makeConfig(34, 20'000));
    std::size_t markets = 0;
    for (std::size_t i = 0; i < events.size(); ++i) {
        if (isMarketSubmit(events[i])) {
            ++markets;
            EXPECT_EQ(events[i].order.price, 0) << describe(events[i], i);
        }
    }
    EXPECT_GT(markets, 0u);
}

// A cancel or modify of an order that is not resting would be rejected by the
// book, so each one must name an order resting at that point in the stream.
TEST(EventGeneratorGenerationTest, CancelsAndModifiesReferenceRestingOrders) {
    const std::vector<Event> events = generate(makeConfig(35, 50'000));
    const ReferenceStats stats = replayAgainstReference(events);
    EXPECT_EQ(stats.staleReferences, 0u);
    EXPECT_EQ(stats.rejected, 0u);
    EXPECT_GT(stats.cancels, 0u);
    EXPECT_GT(stats.modifies, 0u);
}

// ===========================================================================
// 3. Empty order book handling
// ===========================================================================

// The book starts empty, so the very first event must be a limit submit, for
// every seed and every mix of weights.
TEST(EventGeneratorEmptyBookTest, FirstEventIsAlwaysALimitSubmission) {
    for (std::uint32_t seed = 1; seed <= 50; ++seed) {
        GeneratorConfig config = makeConfig(seed, 1);
        config.limitWeight = static_cast<std::uint8_t>(seed % 2);  // sometimes 0
        config.cancellationWeight = 100;
        config.modificationWeight = 100;
        config.marketWeight = 100;
        const std::vector<Event> events = generate(config);
        ASSERT_EQ(events.size(), 1u);
        EXPECT_TRUE(isLimitSubmit(events[0])) << "seed " << seed;
    }
}

// A market-heavy, low-depth workload empties the book often. After every such
// moment the next event must be a limit submit.
TEST(EventGeneratorEmptyBookTest, NextEventAfterBookEmptiesIsALimitSubmission) {
    GeneratorConfig config = makeConfig(41, 50'000);
    config.limitWeight = 10;
    config.cancellationWeight = 30;
    config.modificationWeight = 10;
    config.marketWeight = 50;
    config.minQuantity = 1;
    config.maxQuantity = 20;
    const std::vector<Event> events = generate(config);
    const ReferenceStats stats = replayAgainstReference(events);
    EXPECT_EQ(stats.badEmptyBookEvents, 0u);
    EXPECT_EQ(stats.emptyStateMismatches, 0u);
    // The workload must actually exercise the rule more than at the start.
    EXPECT_GT(stats.emptyBookEvents, 100u);
}

// Cancel-only and modify-only weightings maximise pressure on the "pick a
// random active id" path. If that path ran on an empty set, randomId() would
// return nullopt and .value() would throw; generation must succeed and never
// emit a cancel or modify while nothing rests.
TEST(EventGeneratorEmptyBookTest, CancelOnlyWorkloadNeverCancelsOnEmptyBook) {
    GeneratorConfig config = makeConfig(42, 10'000);
    config.limitWeight = 0;
    config.cancellationWeight = 100;
    config.modificationWeight = 0;
    config.marketWeight = 0;
    std::vector<Event> events;
    ASSERT_NO_THROW(events = generate(config));
    ASSERT_EQ(events.size(), 10'000u);
    // With one resting order at a time this must alternate limit, cancel.
    for (std::size_t i = 0; i < events.size(); ++i) {
        if (i % 2 == 0) {
            EXPECT_TRUE(isLimitSubmit(events[i])) << describe(events[i], i);
        } else {
            EXPECT_EQ(events[i].eventType, EventType::Cancel) << describe(events[i], i);
            EXPECT_EQ(events[i].order.id, events[i - 1].order.id) << describe(events[i], i);
        }
    }
    const ReferenceStats stats = replayAgainstReference(events);
    EXPECT_EQ(stats.badEmptyBookEvents, 0u);
    EXPECT_EQ(stats.staleReferences, 0u);
}

TEST(EventGeneratorEmptyBookTest, ModifyHeavyWorkloadNeverModifiesOnEmptyBook) {
    GeneratorConfig config = makeConfig(43, 20'000);
    config.limitWeight = 5;
    config.cancellationWeight = 20;
    config.modificationWeight = 75;
    config.marketWeight = 0;
    std::vector<Event> events;
    ASSERT_NO_THROW(events = generate(config));
    const ReferenceStats stats = replayAgainstReference(events);
    EXPECT_EQ(stats.badEmptyBookEvents, 0u);
    EXPECT_EQ(stats.staleReferences, 0u);
    EXPECT_GT(stats.modifies, 0u);
    EXPECT_GT(stats.emptyBookEvents, 1u);
}

// Market-only: a market order on a one-sided book can wipe it out. Each time
// the book is empty a limit must come next, and no market order is sent into
// a fully empty book.
TEST(EventGeneratorEmptyBookTest, MarketOnlyWorkloadRefillsBookWithLimits) {
    GeneratorConfig config = makeConfig(44, 10'000);
    config.limitWeight = 0;
    config.cancellationWeight = 0;
    config.modificationWeight = 0;
    config.marketWeight = 100;
    std::vector<Event> events;
    ASSERT_NO_THROW(events = generate(config));
    const ReferenceStats stats = replayAgainstReference(events);
    EXPECT_EQ(stats.badEmptyBookEvents, 0u);
    EXPECT_EQ(stats.limitSubmits, stats.emptyBookEvents);
    EXPECT_GT(stats.marketSubmits, 0u);
}

// ===========================================================================
// 4. Determinism
// ===========================================================================

// Same config + seed => byte-for-byte the same stream from two separate
// instances. This is what makes a dataset reproducible.
TEST(EventGeneratorDeterminismTest, IdenticalConfigsProduceIdenticalStreams) {
    GeneratorConfig config = makeConfig(1234, 30'000);
    config.minQuantity = 1;
    config.maxQuantity = 50;
    EventGenerator first(config);
    EventGenerator second(config);
    const std::vector<Event> a = first.generateEvents().measuredEvents;
    const std::vector<Event> b = second.generateEvents().measuredEvents;
    ASSERT_EQ(a.size(), b.size());
    for (std::size_t i = 0; i < a.size(); ++i) {
        ASSERT_TRUE(sameEvent(a[i], b[i])) << "streams diverge at " << describe(a[i], i);
    }
}

// Interleaving two generators must not change either stream (no shared state).
TEST(EventGeneratorDeterminismTest, GeneratorsDoNotShareState) {
    const GeneratorConfig configA = makeConfig(77, 5'000);
    const GeneratorConfig configB = makeConfig(78, 5'000);
    const std::vector<Event> aAlone = generate(configA);

    EventGenerator a(configA);
    EventGenerator b(configB);
    const std::vector<Event> bFirst = b.generateEvents().measuredEvents;
    const std::vector<Event> aAfter = a.generateEvents().measuredEvents;

    ASSERT_EQ(aAlone.size(), aAfter.size());
    for (std::size_t i = 0; i < aAlone.size(); ++i) {
        ASSERT_TRUE(sameEvent(aAlone[i], aAfter[i])) << "diverge at " << describe(aAlone[i], i);
    }
    EXPECT_EQ(bFirst.size(), 5'000u);
}

// The seed must actually feed the RNG.
TEST(EventGeneratorDeterminismTest, DifferentSeedsProduceDifferentStreams) {
    const std::vector<Event> a = generate(makeConfig(1, 10'000));
    const std::vector<Event> b = generate(makeConfig(2, 10'000));
    ASSERT_EQ(a.size(), b.size());
    std::size_t differing = 0;
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (!sameEvent(a[i], b[i])) { ++differing; }
    }
    // Not just "some" difference: a real workload should diverge broadly.
    EXPECT_GT(differing, a.size() / 2);
}

// ===========================================================================
// 5. Replay compatibility
// ===========================================================================

// A generated dataset is only useful if a fresh book accepts all of it.
TEST(EventGeneratorReplayTest, DefaultWorkloadIsFullyAcceptedAcrossSeeds) {
    for (std::uint32_t seed = 100; seed < 110; ++seed) {
        SCOPED_TRACE("seed " + std::to_string(seed));
        const std::vector<Event> events = generate(makeConfig(seed, 20'000));
        expectFullyAccepted(events);
    }
}

// Several deliberately different workload shapes.
TEST(EventGeneratorReplayTest, VariedConfigurationsAreFullyAccepted) {
    struct Shape {
        const char* name;
        std::uint8_t limit, cancel, modify, market, buy;
        Price minPrice, maxPrice;
        Quantity minQuantity, maxQuantity;
    };
    const std::vector<Shape> shapes = {
        {"defaults", 40, 30, 10, 20, 50, 9'900, 10'100, 1, 100},
        {"tight one-tick book", 40, 20, 20, 20, 50, 1'000, 1'000, 1, 10},
        {"two-tick crossing", 50, 10, 20, 20, 50, 1'000, 1'001, 1, 10},
        {"wide prices", 60, 20, 10, 10, 50, 1, 1'000'000, 1, 1'000},
        {"buy-skewed", 50, 20, 10, 20, 90, 9'990, 10'010, 1, 50},
        {"market-heavy", 30, 10, 10, 50, 50, 9'990, 10'010, 1, 20},
        {"modify-heavy", 30, 10, 50, 10, 50, 9'995, 10'005, 1, 30},
        {"unit quantities", 40, 30, 10, 20, 50, 9'995, 10'005, 1, 1},
    };
    for (const Shape& shape : shapes) {
        SCOPED_TRACE(shape.name);
        for (std::uint32_t seed = 1; seed <= 3; ++seed) {
            SCOPED_TRACE("seed " + std::to_string(seed));
            GeneratorConfig config = makeConfig(seed, 10'000);
            config.limitWeight = shape.limit;
            config.cancellationWeight = shape.cancel;
            config.modificationWeight = shape.modify;
            config.marketWeight = shape.market;
            config.buyProbability = shape.buy;
            config.minPrice = shape.minPrice;
            config.maxPrice = shape.maxPrice;
            config.minQuantity = shape.minQuantity;
            config.maxQuantity = shape.maxQuantity;
            std::vector<Event> events;
            ASSERT_NO_THROW(events = generate(config));
            expectFullyAccepted(events);
            const ReferenceStats stats = replayAgainstReference(events);
            EXPECT_EQ(stats.rejected, 0u);
            EXPECT_EQ(stats.badEmptyBookEvents, 0u);
            EXPECT_EQ(stats.staleReferences, 0u);
        }
    }
}

// The replayed workload must really contain the interesting cases, otherwise
// "everything accepted" would be a weak statement.
TEST(EventGeneratorReplayTest, WorkloadCoversFillsCancelsAndModifies) {
    GeneratorConfig config = makeConfig(500, 50'000);
    config.minPrice = 9'995;
    config.maxPrice = 10'005;
    config.minQuantity = 1;
    config.maxQuantity = 50;
    const std::vector<Event> events = generate(config);
    const ReferenceStats stats = replayAgainstReference(events);
    EXPECT_EQ(stats.rejected, 0u);
    EXPECT_GT(stats.partialFills, 0u);
    EXPECT_GT(stats.fullFills, 0u);
    EXPECT_GT(stats.cancels, 0u);
    EXPECT_GT(stats.modifies, 0u);
    EXPECT_GT(stats.marketSubmits, 0u);
    expectFullyAccepted(events);
}

// Replaying the same dataset into two fresh books gives the same trades.
TEST(EventGeneratorReplayTest, ReplayingTwiceGivesIdenticalTrades) {
    const std::vector<Event> events = generate(makeConfig(600, 20'000));
    OrderBook bookA;
    OrderBook bookB;
    ReplayEngine engineA;
    ReplayEngine engineB;
    const ReplayResult a = engineA.replay(bookA, events);
    const ReplayResult b = engineB.replay(bookB, events);
    ASSERT_EQ(a.trades.size(), b.trades.size());
    EXPECT_GT(a.trades.size(), 0u);
    for (std::size_t i = 0; i < a.trades.size(); ++i) {
        EXPECT_EQ(a.trades[i].makerOrderId, b.trades[i].makerOrderId);
        EXPECT_EQ(a.trades[i].takerOrderId, b.trades[i].takerOrderId);
        EXPECT_EQ(a.trades[i].price, b.trades[i].price);
        EXPECT_EQ(a.trades[i].quantity, b.trades[i].quantity);
    }
    EXPECT_EQ(bookA.bestBid(), bookB.bestBid());
    EXPECT_EQ(bookA.bestAsk(), bookB.bestAsk());
}

// ===========================================================================
// 6. Generator lifecycle
// ===========================================================================

// The generator's internal book is consumed by the first call, so a second call
// would continue from a dirty state. It is defined to throw instead.
TEST(EventGeneratorLifecycleTest, SecondGenerateCallThrowsLogicError) {
    EventGenerator generator(makeConfig(9, 100));
    const std::vector<Event> first = generator.generateEvents().measuredEvents;
    EXPECT_EQ(first.size(), 100u);
    EXPECT_THROW(generator.generateEvents(), std::logic_error);
}

TEST(EventGeneratorLifecycleTest, SecondCallThrowsEvenWhenFirstGeneratedZeroEvents) {
    EventGenerator generator(makeConfig(9, 0));
    const std::vector<Event> first = generator.generateEvents().measuredEvents;
    EXPECT_TRUE(first.empty());
    EXPECT_THROW(generator.generateEvents(), std::logic_error);
}

// ===========================================================================
// 7. Stress
// ===========================================================================

// The roadmap's target size: one million events, all accepted on replay.
TEST(EventGeneratorStressTest, OneMillionEventsAreAllAcceptedOnReplay) {
    GeneratorConfig config;  // defaults: seed 42, 1'000'000 events
    ASSERT_EQ(config.events, 1'000'000u);
    std::vector<Event> events;
    ASSERT_NO_THROW(events = generate(config));
    ASSERT_EQ(events.size(), 1'000'000u);
    expectFullyAccepted(events);
}

// Many smaller workloads with randomly drawn (but valid) configs.
TEST(EventGeneratorStressTest, RandomizedConfigsAcrossManySeedsAreFullyAccepted) {
    std::mt19937 configRng(20261221u);
    std::uniform_int_distribution<int> weight(0, 100);
    std::uniform_int_distribution<int> percent(0, 100);
    std::uniform_int_distribution<Price> basePrice(1, 100'000);
    std::uniform_int_distribution<Price> priceWidth(0, 50);
    std::uniform_int_distribution<Quantity> baseQuantity(1, 20);
    std::uniform_int_distribution<Quantity> quantityWidth(0, 200);

    for (std::uint32_t seed = 1; seed <= 60; ++seed) {
        GeneratorConfig config = makeConfig(seed, 3'000);
        config.limitWeight = static_cast<std::uint8_t>(weight(configRng));
        config.cancellationWeight = static_cast<std::uint8_t>(weight(configRng));
        config.modificationWeight = static_cast<std::uint8_t>(weight(configRng));
        config.marketWeight = static_cast<std::uint8_t>(weight(configRng));
        if (config.limitWeight + config.cancellationWeight + config.modificationWeight +
                config.marketWeight == 0) {
            config.limitWeight = 1;
        }
        config.buyProbability = static_cast<std::uint8_t>(percent(configRng));
        config.minPrice = basePrice(configRng);
        config.maxPrice = config.minPrice + priceWidth(configRng);
        config.minQuantity = baseQuantity(configRng);
        config.maxQuantity = config.minQuantity + quantityWidth(configRng);

        SCOPED_TRACE("seed " + std::to_string(seed) + " weights L/C/Mo/Mk " +
                     std::to_string(config.limitWeight) + "/" +
                     std::to_string(config.cancellationWeight) + "/" +
                     std::to_string(config.modificationWeight) + "/" +
                     std::to_string(config.marketWeight) + " buy% " +
                     std::to_string(config.buyProbability));

        std::vector<Event> events;
        ASSERT_NO_THROW(events = generate(config));
        ASSERT_EQ(events.size(), 3'000u);
        expectFullyAccepted(events);
        const ReferenceStats stats = replayAgainstReference(events);
        EXPECT_EQ(stats.badEmptyBookEvents, 0u);
        EXPECT_EQ(stats.staleReferences, 0u);
        EXPECT_EQ(stats.emptyStateMismatches, 0u);
    }
}
