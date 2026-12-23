// Tests for the benchmark support library (benchmarks/bench_support.*).
//
// The benchmarks themselves are timing tools and are not unit-tested, but the
// pieces that decide *what* they measure and *what they write out* are:
//   - option parsing: every workload/capacity/run flag reaches the right
//     field, defaults stay GeneratorConfig's, and bad input is refused rather
//     than silently becoming 0 (a mistyped --capacity would otherwise make the
//     pooled book reject most of the stream);
//   - generateWorkload: the same config gives the same stream, which is what
//     lets the two books be compared on identical input;
//   - replayAndCount / analyzeWorkload: exact counts on a scripted stream, and
//     identical counts for both books when the pool is large enough;
//   - CSV export: RFC 4180 quoting, round trip through a file, and refusal of
//     ragged rows.

#include "bench_support.hpp"

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "event_generator.hpp"
#include "optimized_order_book.hpp"
#include "order_book.hpp"

namespace {

bench::BenchmarkOptions parse(const std::vector<std::string> &args) { return bench::parseOptions(args); }

Event makeEvent(SequenceNumber sequence, EventType type, OrderId id, Price price, Quantity quantity, Side side,
                OrderType orderType = OrderType::Limit) {
    Event event{};
    event.sequenceNumber = sequence;
    event.eventType = type;
    event.order.id = id;
    event.order.price = price;
    event.order.quantity = quantity;
    event.order.side = side;
    event.order.orderType = orderType;
    return event;
}

// A small stream with a known outcome (book state after each event in the
// comments: resting orders / price levels).
//   1 limit buy  #1 100 x10             -> 1 / 1
//   2 limit buy  #2  99 x5              -> 2 / 2
//   3 limit sell #3 100 x4  (crosses)   -> 1 trade x4 with #1; 2 / 2
//   4 market sell #4 x10                -> trades: #1 x6 @100, #2 x4 @99; 1 / 1
//   5 cancel #99 (unknown)              -> rejected; 1 / 1
//   6 modify #2 -> 98 x3                -> accepted; 1 / 1
//   7 cancel #2                         -> accepted; 0 / 0
//   8 limit buy #5 price 0 (invalid)    -> rejected; 0 / 0
std::vector<Event> scriptedStream() {
    std::vector<Event> events;
    events.push_back(makeEvent(1, EventType::Submit, 1, 100, 10, Side::Buy));
    events.push_back(makeEvent(2, EventType::Submit, 2, 99, 5, Side::Buy));
    events.push_back(makeEvent(3, EventType::Submit, 3, 100, 4, Side::Sell));
    events.push_back(makeEvent(4, EventType::Submit, 4, 0, 10, Side::Sell, OrderType::Market));
    events.push_back(makeEvent(5, EventType::Cancel, 99, 0, 0, Side::Buy));
    events.push_back(makeEvent(6, EventType::Modify, 2, 98, 3, Side::Buy));
    events.push_back(makeEvent(7, EventType::Cancel, 2, 0, 0, Side::Buy));
    events.push_back(makeEvent(8, EventType::Submit, 5, 0, 10, Side::Buy));
    return events;
}

GeneratorConfig smallWorkload() {
    GeneratorConfig config;
    config.seed = 7;
    config.events = 20'000;
    return config;
}

// Passive pricing with an initial population and depth feedback, so both
// phases are non-trivial.
GeneratorConfig populatedWorkload() {
    GeneratorConfig config;
    config.seed = 11;
    config.events = 20'000;
    config.passivePricing = true;
    config.initialDepth = 50;
    config.targetDepth = 50;
    return config;
}

std::string readFile(const std::filesystem::path &path) {
    std::ifstream in(path);
    std::stringstream buffer;
    buffer << in.rdbuf();
    return buffer.str();
}

void expectSameAnalysis(const bench::WorkloadAnalysis &a, const bench::WorkloadAnalysis &b) {
    EXPECT_EQ(a.events, b.events);
    EXPECT_EQ(a.startActiveOrders, b.startActiveOrders);
    EXPECT_EQ(a.startPriceLevels, b.startPriceLevels);
    EXPECT_EQ(a.limitSubmits, b.limitSubmits);
    EXPECT_EQ(a.marketSubmits, b.marketSubmits);
    EXPECT_EQ(a.cancels, b.cancels);
    EXPECT_EQ(a.modifies, b.modifies);
    EXPECT_EQ(a.limitRejected, b.limitRejected);
    EXPECT_EQ(a.marketRejected, b.marketRejected);
    EXPECT_EQ(a.cancelRejected, b.cancelRejected);
    EXPECT_EQ(a.modifyRejected, b.modifyRejected);
    EXPECT_EQ(a.trades, b.trades);
    EXPECT_EQ(a.tradedQuantity, b.tradedQuantity);
    EXPECT_EQ(a.eventsWithTrades, b.eventsWithTrades);
    EXPECT_EQ(a.maxTradesPerEvent, b.maxTradesPerEvent);
    EXPECT_EQ(a.activeOrdersSum, b.activeOrdersSum);
    EXPECT_EQ(a.maxActiveOrders, b.maxActiveOrders);
    EXPECT_EQ(a.priceLevelsSum, b.priceLevelsSum);
    EXPECT_EQ(a.maxPriceLevels, b.maxPriceLevels);
    EXPECT_EQ(a.emptyBookEvents, b.emptyBookEvents);
    EXPECT_EQ(a.finalActiveOrders, b.finalActiveOrders);
    EXPECT_EQ(a.finalPriceLevels, b.finalPriceLevels);
}

}  // namespace

// ---------------------------------------------------------------------------
// Option parsing
// ---------------------------------------------------------------------------

// No flags must mean "GeneratorConfig's defaults, both books, auto capacity",
// so a bare run measures the same workload as before this change.
TEST(BenchOptionsTest, NoArgumentsKeepsGeneratorDefaultsAndRunsBothBooks) {
    const bench::BenchmarkOptions options = parse({});
    const GeneratorConfig defaults;
    EXPECT_EQ(options.workload.seed, defaults.seed);
    EXPECT_EQ(options.workload.events, defaults.events);
    EXPECT_EQ(options.workload.limitWeight, defaults.limitWeight);
    EXPECT_EQ(options.workload.cancellationWeight, defaults.cancellationWeight);
    EXPECT_EQ(options.workload.modificationWeight, defaults.modificationWeight);
    EXPECT_EQ(options.workload.marketWeight, defaults.marketWeight);
    EXPECT_EQ(options.workload.buyProbability, defaults.buyProbability);
    EXPECT_EQ(options.workload.minPrice, defaults.minPrice);
    EXPECT_EQ(options.workload.maxPrice, defaults.maxPrice);
    EXPECT_EQ(options.workload.minQuantity, defaults.minQuantity);
    EXPECT_EQ(options.workload.maxQuantity, defaults.maxQuantity);
    EXPECT_EQ(options.workload.passivePricing, defaults.passivePricing);
    EXPECT_EQ(options.workload.minBuyPrice, defaults.minBuyPrice);
    EXPECT_EQ(options.workload.maxBuyPrice, defaults.maxBuyPrice);
    EXPECT_EQ(options.workload.minSellPrice, defaults.minSellPrice);
    EXPECT_EQ(options.workload.maxSellPrice, defaults.maxSellPrice);
    EXPECT_EQ(options.workload.initialDepth, defaults.initialDepth);
    EXPECT_EQ(options.workload.targetDepth, defaults.targetDepth);
    EXPECT_FALSE(options.poolCapacity.has_value());
    EXPECT_EQ(options.warmupRuns, 2);
    EXPECT_EQ(options.measuredRuns, 10);
    EXPECT_TRUE(options.runStandard);
    EXPECT_TRUE(options.runPooled);
    EXPECT_TRUE(options.csvPath.empty());
    EXPECT_FALSE(options.showHelp);
}

// Every workload flag must land in its own GeneratorConfig field; a mix-up
// (e.g. cancel weight written into modify weight) would silently change the
// workload being benchmarked.
TEST(BenchOptionsTest, EveryWorkloadFlagSetsItsField) {
    const bench::BenchmarkOptions options =
        parse({"--seed", "123", "--events", "5000", "--limit-weight", "11", "--cancel-weight", "12",
               "--modify-weight", "13", "--market-weight", "14", "--buy-probability", "60", "--min-price", "500",
               "--max-price", "600", "--min-quantity", "2", "--max-quantity", "9"});
    EXPECT_EQ(options.workload.seed, 123u);
    EXPECT_EQ(options.workload.events, 5000u);
    EXPECT_EQ(options.workload.limitWeight, 11);
    EXPECT_EQ(options.workload.cancellationWeight, 12);
    EXPECT_EQ(options.workload.modificationWeight, 13);
    EXPECT_EQ(options.workload.marketWeight, 14);
    EXPECT_EQ(options.workload.buyProbability, 60);
    EXPECT_EQ(options.workload.minPrice, 500);
    EXPECT_EQ(options.workload.maxPrice, 600);
    EXPECT_EQ(options.workload.minQuantity, 2);
    EXPECT_EQ(options.workload.maxQuantity, 9);
}

TEST(BenchOptionsTest, EveryExtendedGeneratorFlagSetsItsField) {
    const bench::BenchmarkOptions options =
        parse({"--passive-pricing", "on", "--min-buy-price", "900", "--max-buy-price", "990", "--min-sell-price",
               "1010", "--max-sell-price", "1100", "--initial-depth", "250", "--target-depth", "300"});
    EXPECT_TRUE(options.workload.passivePricing);
    EXPECT_EQ(options.workload.minBuyPrice, 900);
    EXPECT_EQ(options.workload.maxBuyPrice, 990);
    EXPECT_EQ(options.workload.minSellPrice, 1010);
    EXPECT_EQ(options.workload.maxSellPrice, 1100);
    EXPECT_EQ(options.workload.initialDepth, 250u);
    EXPECT_EQ(options.workload.targetDepth, 300u);
}

TEST(BenchOptionsTest, PassivePricingAcceptsBooleanSpellings) {
    EXPECT_TRUE(parse({"--passive-pricing", "on"}).workload.passivePricing);
    EXPECT_TRUE(parse({"--passive-pricing", "true"}).workload.passivePricing);
    EXPECT_TRUE(parse({"--passive-pricing", "1"}).workload.passivePricing);
    EXPECT_FALSE(parse({"--passive-pricing", "on", "--passive-pricing", "off"}).workload.passivePricing);
    EXPECT_FALSE(parse({"--passive-pricing", "true", "--passive-pricing", "false"}).workload.passivePricing);
    EXPECT_FALSE(parse({"--passive-pricing", "1", "--passive-pricing", "0"}).workload.passivePricing);
    EXPECT_THROW(parse({"--passive-pricing", "yes"}), std::invalid_argument);
    EXPECT_THROW(parse({"--passive-pricing"}), std::invalid_argument);
    EXPECT_THROW(parse({"--initial-depth", "-1"}), std::invalid_argument);
    EXPECT_THROW(parse({"--target-depth", "x"}), std::invalid_argument);
}

TEST(BenchOptionsTest, RunCapacityAndCsvFlagsSetTheirFields) {
    const bench::BenchmarkOptions options =
        parse({"--capacity", "4096", "--warmup", "0", "--runs", "3", "--csv", "results/out.csv"});
    ASSERT_TRUE(options.poolCapacity.has_value());
    EXPECT_EQ(options.poolCapacity.value(), 4096u);
    EXPECT_EQ(options.warmupRuns, 0);
    EXPECT_EQ(options.measuredRuns, 3);
    EXPECT_EQ(options.csvPath, "results/out.csv");
}

TEST(BenchOptionsTest, BookFlagSelectsImplementations) {
    const bench::BenchmarkOptions standard = parse({"--book", "standard"});
    EXPECT_TRUE(standard.runStandard);
    EXPECT_FALSE(standard.runPooled);

    const bench::BenchmarkOptions pooled = parse({"--book", "pooled"});
    EXPECT_FALSE(pooled.runStandard);
    EXPECT_TRUE(pooled.runPooled);

    const bench::BenchmarkOptions both = parse({"--book", "pooled", "--book", "both"});
    EXPECT_TRUE(both.runStandard);
    EXPECT_TRUE(both.runPooled);
}

TEST(BenchOptionsTest, HelpFlagsSetShowHelp) {
    EXPECT_TRUE(parse({"--help"}).showHelp);
    EXPECT_TRUE(parse({"-h"}).showHelp);
}

TEST(BenchOptionsTest, NegativePricesAreAccepted) {
    const bench::BenchmarkOptions options = parse({"--min-price", "-5"});
    EXPECT_EQ(options.workload.minPrice, -5);
}

// Parsing starts from the supplied defaults, so a tool can change its own
// defaults (e.g. fewer events) without losing command-line overrides.
TEST(BenchOptionsTest, ParsingStartsFromSuppliedDefaults) {
    bench::BenchmarkOptions defaults;
    defaults.workload.events = 777;
    defaults.measuredRuns = 4;
    const bench::BenchmarkOptions options = bench::parseOptions({"--runs", "6"}, defaults);
    EXPECT_EQ(options.workload.events, 777u);
    EXPECT_EQ(options.measuredRuns, 6);
}

// Bad input must throw instead of becoming 0 or a truncated value.
TEST(BenchOptionsTest, InvalidInputThrows) {
    EXPECT_THROW(parse({"--unknown", "1"}), std::invalid_argument);
    EXPECT_THROW(parse({"--events"}), std::invalid_argument);                  // missing value
    EXPECT_THROW(parse({"--events", "abc"}), std::invalid_argument);
    EXPECT_THROW(parse({"--events", "10k"}), std::invalid_argument);            // trailing junk
    EXPECT_THROW(parse({"--events", "-1"}), std::invalid_argument);             // negative unsigned
    EXPECT_THROW(parse({"--events", ""}), std::invalid_argument);
    EXPECT_THROW(parse({"--capacity", "1.5"}), std::invalid_argument);
    EXPECT_THROW(parse({"--limit-weight", "256"}), std::invalid_argument);      // out of uint8 range
    EXPECT_THROW(parse({"--seed", "4294967296"}), std::invalid_argument);       // out of uint32 range
    EXPECT_THROW(parse({"--max-quantity", "2147483648"}), std::invalid_argument);  // out of int32 range
    EXPECT_THROW(parse({"--min-price", "-"}), std::invalid_argument);
    EXPECT_THROW(parse({"--book", "fast"}), std::invalid_argument);
    EXPECT_THROW(parse({"--csv", ""}), std::invalid_argument);
}

TEST(BenchOptionsTest, UsageMentionsEveryFlag) {
    const std::string text = bench::usage("prog");
    const std::vector<std::string> flags = {
        "--seed", "--events", "--limit-weight", "--cancel-weight", "--modify-weight", "--market-weight",
        "--buy-probability", "--min-price", "--max-price", "--min-quantity", "--max-quantity", "--passive-pricing",
        "--min-buy-price", "--max-buy-price", "--min-sell-price", "--max-sell-price", "--initial-depth",
        "--target-depth", "--book",
        "--capacity", "--warmup", "--runs", "--csv", "--help"};
    for (const std::string &flag : flags) {
        EXPECT_NE(text.find(flag), std::string::npos) << flag;
    }
}

// Without --capacity the pool holds one slot per submission it could see
// (initial population + measured events), which can never fill, so both
// books see identical behaviour by default.
TEST(BenchOptionsTest, CapacityDefaultsToInitialDepthPlusEventCount) {
    const bench::BenchmarkOptions automatic = parse({"--events", "1234"});
    EXPECT_EQ(bench::effectivePoolCapacity(automatic), 1234u);

    const bench::BenchmarkOptions populated = parse({"--events", "1234", "--initial-depth", "100"});
    EXPECT_EQ(bench::effectivePoolCapacity(populated), 1334u);

    const bench::BenchmarkOptions explicitCapacity = parse({"--events", "1234", "--capacity", "50"});
    EXPECT_EQ(bench::effectivePoolCapacity(explicitCapacity), 50u);
}

// ---------------------------------------------------------------------------
// Workload generation
// ---------------------------------------------------------------------------

// The comparison is only fair if both books get the same stream: the same
// config must reproduce it exactly, and a different seed must not.
TEST(BenchWorkloadTest, SameConfigGivesIdenticalStream) {
    const std::vector<Event> first = bench::generateWorkload(smallWorkload()).measuredEvents;
    const std::vector<Event> second = bench::generateWorkload(smallWorkload()).measuredEvents;
    ASSERT_EQ(first.size(), smallWorkload().events);
    ASSERT_EQ(first.size(), second.size());
    for (std::size_t i = 0; i < first.size(); ++i) {
        ASSERT_EQ(first[i].sequenceNumber, second[i].sequenceNumber) << i;
        ASSERT_EQ(first[i].eventType, second[i].eventType) << i;
        ASSERT_EQ(first[i].order.id, second[i].order.id) << i;
        ASSERT_EQ(first[i].order.price, second[i].order.price) << i;
        ASSERT_EQ(first[i].order.quantity, second[i].order.quantity) << i;
        ASSERT_EQ(first[i].order.side, second[i].order.side) << i;
        ASSERT_EQ(first[i].order.orderType, second[i].order.orderType) << i;
    }
}

TEST(BenchWorkloadTest, DifferentSeedGivesDifferentStream) {
    GeneratorConfig other = smallWorkload();
    other.seed = 8;
    const std::vector<Event> first = bench::generateWorkload(smallWorkload()).measuredEvents;
    const std::vector<Event> second = bench::generateWorkload(other).measuredEvents;
    ASSERT_EQ(first.size(), second.size());
    bool differs = false;
    for (std::size_t i = 0; i < first.size() && !differs; ++i) {
        differs = first[i].eventType != second[i].eventType || first[i].order.price != second[i].order.price ||
                  first[i].order.quantity != second[i].order.quantity;
    }
    EXPECT_TRUE(differs);
}

TEST(BenchWorkloadTest, DescriptionNamesSeedAndEventCount) {
    const std::string text = bench::describeWorkload(smallWorkload());
    EXPECT_NE(text.find("seed 7"), std::string::npos) << text;
    EXPECT_NE(text.find("20000 events"), std::string::npos) << text;
    EXPECT_NE(text.find("passive off"), std::string::npos) << text;
}

TEST(BenchWorkloadTest, DescriptionNamesExtendedSettings) {
    const std::string text = bench::describeWorkload(populatedWorkload());
    EXPECT_NE(text.find("passive on (buy 9900-9999, sell 10001-10100)"), std::string::npos) << text;
    EXPECT_NE(text.find("initial depth 50"), std::string::npos) << text;
    EXPECT_NE(text.find("target depth 50"), std::string::npos) << text;
}

// Both phases must be reproduced exactly, not just the measured stream.
TEST(BenchWorkloadTest, SameConfigGivesIdenticalInitialPhase) {
    const GeneratedWorkload first = bench::generateWorkload(populatedWorkload());
    const GeneratedWorkload second = bench::generateWorkload(populatedWorkload());
    ASSERT_EQ(first.initialEvents.size(), 50u);
    ASSERT_EQ(first.initialEvents.size(), second.initialEvents.size());
    for (std::size_t i = 0; i < first.initialEvents.size(); ++i) {
        ASSERT_EQ(first.initialEvents[i].order.id, second.initialEvents[i].order.id) << i;
        ASSERT_EQ(first.initialEvents[i].order.price, second.initialEvents[i].order.price) << i;
        ASSERT_EQ(first.initialEvents[i].order.quantity, second.initialEvents[i].order.quantity) << i;
        ASSERT_EQ(first.initialEvents[i].order.side, second.initialEvents[i].order.side) << i;
    }
    ASSERT_EQ(first.measuredEvents.size(), second.measuredEvents.size());
}

// ---------------------------------------------------------------------------
// Initial population
// ---------------------------------------------------------------------------

// populateBook is what every benchmark run does before starting its timer;
// it must leave both books with exactly initialDepth resting orders and the
// same top of book.
TEST(BenchPopulateTest, BothBooksStartFromIdenticalPopulatedState) {
    const GeneratedWorkload workload = bench::generateWorkload(populatedWorkload());
    OrderBook standard;
    OptimizedOrderBook pooled(std::in_place, std::size_t{50});
    bench::populateBook(standard, workload.initialEvents);
    bench::populateBook(pooled, workload.initialEvents);
    EXPECT_EQ(standard.activeOrderCount(), 50u);
    EXPECT_EQ(pooled.activeOrderCount(), 50u);
    EXPECT_EQ(pooled.priceLevelCount(), standard.priceLevelCount());
    EXPECT_EQ(pooled.bestBid(), standard.bestBid());
    EXPECT_EQ(pooled.bestAsk(), standard.bestAsk());
}

// A pool smaller than the population cannot reproduce the initial book, so
// the benchmark must stop rather than time a different workload.
TEST(BenchPopulateTest, PoolSmallerThanInitialDepthThrows) {
    const GeneratedWorkload workload = bench::generateWorkload(populatedWorkload());
    OptimizedOrderBook pooled(std::in_place, std::size_t{49});
    EXPECT_THROW(bench::populateBook(pooled, workload.initialEvents), std::runtime_error);
}

TEST(BenchPopulateTest, CrossingInitialEventThrows) {
    std::vector<Event> events;
    events.push_back(makeEvent(1, EventType::Submit, 1, 100, 10, Side::Buy));
    events.push_back(makeEvent(2, EventType::Submit, 2, 100, 10, Side::Sell));
    OrderBook book;
    EXPECT_THROW(bench::populateBook(book, events), std::runtime_error);
}

TEST(BenchPopulateTest, EmptyInitialPhaseLeavesBookEmpty) {
    OrderBook book;
    bench::populateBook(book, std::vector<Event>{});
    EXPECT_EQ(book.activeOrderCount(), 0u);
}

// ---------------------------------------------------------------------------
// Replay counting and workload analysis
// ---------------------------------------------------------------------------

TEST(BenchReplayCountTest, ScriptedStreamCountsAreExact) {
    OrderBook book;
    const bench::ReplayCounts counts = bench::replayAndCount(book, scriptedStream());
    EXPECT_EQ(counts.processed, 8u);
    EXPECT_EQ(counts.accepted, 6u);
    EXPECT_EQ(counts.rejected, 2u);
    EXPECT_EQ(counts.trades, 3u);
}

// With capacity >= events the pooled book must do exactly what OrderBook
// does; this is the check the throughput benchmark relies on.
TEST(BenchReplayCountTest, BothBooksGiveIdenticalCountsWithSufficientCapacity) {
    const std::vector<Event> events = bench::generateWorkload(smallWorkload()).measuredEvents;
    OrderBook standard;
    OptimizedOrderBook pooled(std::in_place, events.size());
    const bench::ReplayCounts standardCounts = bench::replayAndCount(standard, events);
    const bench::ReplayCounts pooledCounts = bench::replayAndCount(pooled, events);
    EXPECT_EQ(standardCounts.processed, events.size());
    EXPECT_EQ(pooledCounts.processed, standardCounts.processed);
    EXPECT_EQ(pooledCounts.accepted, standardCounts.accepted);
    EXPECT_EQ(pooledCounts.rejected, standardCounts.rejected);
    EXPECT_EQ(pooledCounts.trades, standardCounts.trades);
}

// A too-small pool must show up as extra rejections, not be hidden.
TEST(BenchReplayCountTest, UndersizedPoolShowsExtraRejections) {
    std::vector<Event> events;
    events.push_back(makeEvent(1, EventType::Submit, 1, 100, 10, Side::Buy));
    events.push_back(makeEvent(2, EventType::Submit, 2, 99, 10, Side::Buy));
    events.push_back(makeEvent(3, EventType::Submit, 3, 98, 10, Side::Buy));

    OrderBook standard;
    OptimizedOrderBook pooled(std::in_place, std::size_t{1});
    const bench::ReplayCounts standardCounts = bench::replayAndCount(standard, events);
    const bench::ReplayCounts pooledCounts = bench::replayAndCount(pooled, events);
    EXPECT_EQ(standardCounts.rejected, 0u);
    EXPECT_EQ(pooledCounts.accepted, 1u);
    EXPECT_EQ(pooledCounts.rejected, 2u);
}

TEST(BenchAnalysisTest, ScriptedStreamAnalysisIsExact) {
    OrderBook book;
    const bench::WorkloadAnalysis a = bench::analyzeWorkload(book, scriptedStream());
    EXPECT_EQ(a.events, 8u);
    EXPECT_EQ(a.limitSubmits, 4u);
    EXPECT_EQ(a.marketSubmits, 1u);
    EXPECT_EQ(a.cancels, 2u);
    EXPECT_EQ(a.modifies, 1u);
    EXPECT_EQ(a.limitRejected, 1u);
    EXPECT_EQ(a.marketRejected, 0u);
    EXPECT_EQ(a.cancelRejected, 1u);
    EXPECT_EQ(a.modifyRejected, 0u);
    EXPECT_EQ(a.rejected(), 2u);
    EXPECT_EQ(a.trades, 3u);
    EXPECT_EQ(a.tradedQuantity, 14u);
    EXPECT_EQ(a.eventsWithTrades, 2u);
    EXPECT_EQ(a.maxTradesPerEvent, 2u);
    EXPECT_EQ(a.activeOrdersSum, 8u);   // 1+2+2+1+1+1+0+0
    EXPECT_EQ(a.maxActiveOrders, 2u);
    EXPECT_EQ(a.priceLevelsSum, 8u);
    EXPECT_EQ(a.maxPriceLevels, 2u);
    EXPECT_EQ(a.emptyBookEvents, 2u);
    EXPECT_EQ(a.finalActiveOrders, 0u);
    EXPECT_EQ(a.finalPriceLevels, 0u);
}

// Event-type counts must add up to the stream, so proportions sum to 100%.
TEST(BenchAnalysisTest, EventTypeCountsSumToStreamLength) {
    const std::vector<Event> events = bench::generateWorkload(smallWorkload()).measuredEvents;
    OrderBook book;
    const bench::WorkloadAnalysis a = bench::analyzeWorkload(book, events);
    EXPECT_EQ(a.events, events.size());
    EXPECT_EQ(a.limitSubmits + a.marketSubmits + a.cancels + a.modifies, a.events);
    EXPECT_LE(a.rejected(), a.events);
    EXPECT_LE(a.emptyBookEvents, a.events);
}

TEST(BenchAnalysisTest, BothBooksGiveIdenticalAnalysisWithSufficientCapacity) {
    const std::vector<Event> events = bench::generateWorkload(smallWorkload()).measuredEvents;
    OrderBook standard;
    OptimizedOrderBook pooled(std::in_place, events.size());
    expectSameAnalysis(bench::analyzeWorkload(standard, events), bench::analyzeWorkload(pooled, events));
}

// Analysing the initial phase and then the measured phase on the same book
// must keep the two apart: the measured phase starts from the populated book,
// and its depth statistics only cover measured events.
TEST(BenchAnalysisTest, InitialAndMeasuredPhasesAreReportedSeparately) {
    const GeneratedWorkload workload = bench::generateWorkload(populatedWorkload());
    OrderBook book;
    const bench::WorkloadAnalysis initial = bench::analyzeWorkload(book, workload.initialEvents);
    const bench::WorkloadAnalysis measured = bench::analyzeWorkload(book, workload.measuredEvents);

    EXPECT_EQ(initial.events, 50u);
    EXPECT_EQ(initial.startActiveOrders, 0u);
    EXPECT_EQ(initial.limitSubmits, 50u);
    EXPECT_EQ(initial.rejected(), 0u);
    EXPECT_EQ(initial.trades, 0u);
    EXPECT_EQ(initial.finalActiveOrders, 50u);
    EXPECT_EQ(initial.maxActiveOrders, 50u);

    EXPECT_EQ(measured.events, workload.measuredEvents.size());
    EXPECT_EQ(measured.startActiveOrders, 50u);
    EXPECT_EQ(measured.startPriceLevels, initial.finalPriceLevels);
    EXPECT_EQ(measured.limitSubmits + measured.marketSubmits + measured.cancels + measured.modifies,
              measured.events);
}

TEST(BenchAnalysisTest, BothBooksGiveIdenticalPhasedAnalysisWithSufficientCapacity) {
    const GeneratedWorkload workload = bench::generateWorkload(populatedWorkload());
    const std::size_t capacity = workload.initialEvents.size() + workload.measuredEvents.size();
    OrderBook standard;
    OptimizedOrderBook pooled(std::in_place, capacity);
    expectSameAnalysis(bench::analyzeWorkload(standard, workload.initialEvents),
                       bench::analyzeWorkload(pooled, workload.initialEvents));
    expectSameAnalysis(bench::analyzeWorkload(standard, workload.measuredEvents),
                       bench::analyzeWorkload(pooled, workload.measuredEvents));
}

// A full pool rejects limit submits only; the analysis must attribute those
// rejections to the limit row and cap the depth at the capacity.
TEST(BenchAnalysisTest, UndersizedPoolRejectionsAreAttributedToLimitOrders) {
    const std::vector<Event> events = bench::generateWorkload(smallWorkload()).measuredEvents;
    OrderBook standard;
    OptimizedOrderBook pooled(std::in_place, std::size_t{2});
    const bench::WorkloadAnalysis s = bench::analyzeWorkload(standard, events);
    const bench::WorkloadAnalysis p = bench::analyzeWorkload(pooled, events);
    ASSERT_GT(s.maxActiveOrders, 2u) << "workload too shallow for this test";
    EXPECT_GT(p.limitRejected, s.limitRejected);
    EXPECT_LE(p.maxActiveOrders, 2u);
    EXPECT_EQ(p.limitSubmits, s.limitSubmits);  // type counts come from the stream
}

// ---------------------------------------------------------------------------
// CSV
// ---------------------------------------------------------------------------

TEST(BenchCsvTest, EscapeLeavesPlainFieldsAlone) {
    EXPECT_EQ(bench::csvEscape("standard"), "standard");
    EXPECT_EQ(bench::csvEscape(""), "");
    EXPECT_EQ(bench::csvEscape("12.5000"), "12.5000");
}

TEST(BenchCsvTest, EscapeQuotesSpecialCharacters) {
    EXPECT_EQ(bench::csvEscape("a,b"), "\"a,b\"");
    EXPECT_EQ(bench::csvEscape("say \"hi\""), "\"say \"\"hi\"\"\"");
    EXPECT_EQ(bench::csvEscape("line\nbreak"), "\"line\nbreak\"");
    EXPECT_EQ(bench::csvEscape("cr\rhere"), "\"cr\rhere\"");
}

TEST(BenchCsvTest, LineJoinsEscapedFields) {
    EXPECT_EQ(bench::csvLine({"a", "b,c", ""}), "a,\"b,c\",");
    EXPECT_EQ(bench::csvLine({}), "");
}

TEST(BenchCsvTest, FormatDoubleUsesFixedDecimals) {
    EXPECT_EQ(bench::formatDouble(1.5), "1.5000");
    EXPECT_EQ(bench::formatDouble(2.0, 0), "2");
    EXPECT_EQ(bench::formatDouble(0.126, 2), "0.13");
}

class BenchCsvFileTest : public ::testing::Test {
protected:
    void SetUp() override {
        const ::testing::TestInfo *info = ::testing::UnitTest::GetInstance()->current_test_info();
        directory = std::filesystem::temp_directory_path() /
                    (std::string("mmsim_bench_csv_") + info->name());
        std::filesystem::remove_all(directory);
    }
    void TearDown() override { std::filesystem::remove_all(directory); }

    std::filesystem::path directory;
};

TEST_F(BenchCsvFileTest, WritesHeaderAndRowsAndCreatesParentDirectory) {
    const std::filesystem::path path = directory / "nested" / "out.csv";
    bench::writeCsv(path.string(), {"book", "note"}, {{"standard", "ok"}, {"pooled", "x,y"}});
    EXPECT_EQ(readFile(path), "book,note\nstandard,ok\npooled,\"x,y\"\n");
}

TEST_F(BenchCsvFileTest, OverwritesExistingFile) {
    const std::filesystem::path path = directory / "out.csv";
    bench::writeCsv(path.string(), {"a"}, {{"1"}, {"2"}});
    bench::writeCsv(path.string(), {"a"}, {{"3"}});
    EXPECT_EQ(readFile(path), "a\n3\n");
}

// A ragged row would shift columns in the output; refuse it before writing.
TEST_F(BenchCsvFileTest, RowWidthMismatchThrowsAndWritesNothing) {
    const std::filesystem::path path = directory / "out.csv";
    EXPECT_THROW(bench::writeCsv(path.string(), {"a", "b"}, {{"1", "2"}, {"3"}}), std::invalid_argument);
    EXPECT_FALSE(std::filesystem::exists(path));
}

TEST_F(BenchCsvFileTest, UnwritablePathThrows) {
    std::filesystem::create_directories(directory);
    // The target is an existing directory, which cannot be opened as a file.
    EXPECT_THROW(bench::writeCsv(directory.string(), {"a"}, {}), std::runtime_error);
}
