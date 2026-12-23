#pragma once

// Shared infrastructure for the benchmark and analysis executables:
//   - command-line options for the workload (GeneratorConfig fields), pool
//     capacity, run counts, which books to run, and a CSV output path;
//   - generating one workload (initial population + measured stream) that
//     every book replays;
//   - populating a fresh book with the initial events (never timed);
//   - replaying a stream into a book and counting the outcome;
//   - writing results as CSV.
//
// No financial or sampling logic lives here: the workload is whatever
// EventGenerator produces for the given GeneratorConfig.

#include "event_generator.hpp"
#include "optimized_order_book.hpp"
#include "order_book.hpp"
#include "replay_engine.hpp"
#include "types.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace bench {

struct BenchmarkOptions {
    GeneratorConfig workload{};                  // passed to EventGenerator unchanged
    std::optional<std::size_t> poolCapacity{};   // unset: initialDepth + events slots (always sufficient)
    int warmupRuns = 2;
    int measuredRuns = 10;
    bool runStandard = true;
    bool runPooled = true;
    std::string csvPath{};                       // empty: no CSV
    bool showHelp = false;
};

// Parses arguments after the program name. Unknown flags, missing values,
// malformed or out-of-range numbers throw std::invalid_argument. Values are
// only range-checked for their type; EventGenerator still validates the
// GeneratorConfig as a whole.
BenchmarkOptions parseOptions(const std::vector<std::string> &args,
                              const BenchmarkOptions &defaults = BenchmarkOptions{});

std::string usage(const std::string &programName);

// The pool capacity actually used: the option, or
// workload.initialDepth + workload.events if unset. A book can never hold
// more resting orders than the number of submissions it has seen, so the
// default can never fill.
std::size_t effectivePoolCapacity(const BenchmarkOptions &options);

// One workload for all books in a process (EventGenerator::generateEvents).
GeneratedWorkload generateWorkload(const GeneratorConfig &workload);

// One-line description of the workload for console headers.
std::string describeWorkload(const GeneratorConfig &workload);

// Replays the initial-population events into a book before any timing.
// Every one must be accepted without trades; otherwise the book does not
// start from the generator's intended state (typically: --capacity smaller
// than --initial-depth) and std::runtime_error is thrown.
template <typename Book>
void populateBook(Book &book, const std::vector<Event> &initialEvents) {
    ReplayEngine engine;
    for (const Event &event : initialEvents) {
        const OrderResult result = engine.processEvent(book, event);
        if (!result.orderAccepted || !result.trades.empty()) {
            throw std::runtime_error("initial population event " + std::to_string(event.sequenceNumber) +
                                     (result.orderAccepted ? " traded" : " was rejected") +
                                     "; the book cannot start from the intended state (is --capacity at least "
                                     "--initial-depth?)");
        }
    }
}

// What a replay of a stream did to a book.
struct ReplayCounts {
    std::uint64_t processed = 0;
    std::uint64_t accepted = 0;
    std::uint64_t rejected = 0;
    std::uint64_t trades = 0;
};

// Replays every event, counting instead of throwing on rejection.
template <typename Book>
ReplayCounts replayAndCount(Book &book, const std::vector<Event> &events) {
    ReplayEngine engine;
    ReplayCounts counts;
    for (const Event &event : events) {
        const OrderResult result = engine.processEvent(book, event);
        ++counts.processed;
        if (result.orderAccepted) { ++counts.accepted; } else { ++counts.rejected; }
        counts.trades += static_cast<std::uint64_t>(result.trades.size());
    }
    return counts;
}

// What one phase of a workload did to a book, for analyze_workload. Call it
// once with initialEvents on a fresh book, then with measuredEvents on the
// same book, so measured-phase depth statistics exclude the population phase.
// Depth figures are observed after each event. Event-type counts come from
// the stream itself; accepted/rejected come from the book.
struct WorkloadAnalysis {
    std::uint64_t events = 0;

    // Book state before the first event of the analysed phase.
    std::size_t startActiveOrders = 0;
    std::size_t startPriceLevels = 0;

    std::uint64_t limitSubmits = 0;
    std::uint64_t marketSubmits = 0;
    std::uint64_t cancels = 0;
    std::uint64_t modifies = 0;

    std::uint64_t limitRejected = 0;
    std::uint64_t marketRejected = 0;
    std::uint64_t cancelRejected = 0;
    std::uint64_t modifyRejected = 0;

    std::uint64_t trades = 0;
    std::uint64_t tradedQuantity = 0;
    std::uint64_t eventsWithTrades = 0;
    std::size_t maxTradesPerEvent = 0;

    std::uint64_t activeOrdersSum = 0;
    std::size_t maxActiveOrders = 0;
    std::uint64_t priceLevelsSum = 0;
    std::size_t maxPriceLevels = 0;
    std::uint64_t emptyBookEvents = 0;     // book had no resting orders after the event
    std::size_t finalActiveOrders = 0;
    std::size_t finalPriceLevels = 0;

    std::uint64_t rejected() const { return limitRejected + marketRejected + cancelRejected + modifyRejected; }
};

template <typename Book>
WorkloadAnalysis analyzeWorkload(Book &book, const std::vector<Event> &events) {
    ReplayEngine engine;
    WorkloadAnalysis a;
    a.startActiveOrders = book.activeOrderCount();
    a.startPriceLevels = book.priceLevelCount();
    for (const Event &event : events) {
        const OrderResult result = engine.processEvent(book, event);
        ++a.events;
        const bool rejected = !result.orderAccepted;
        switch (event.eventType) {
            case EventType::Submit:
                if (event.order.orderType == OrderType::Limit) {
                    ++a.limitSubmits;
                    a.limitRejected += rejected ? 1u : 0u;
                } else {
                    ++a.marketSubmits;
                    a.marketRejected += rejected ? 1u : 0u;
                }
                break;
            case EventType::Cancel:
                ++a.cancels;
                a.cancelRejected += rejected ? 1u : 0u;
                break;
            case EventType::Modify:
                ++a.modifies;
                a.modifyRejected += rejected ? 1u : 0u;
                break;
        }

        const std::size_t trades = result.trades.size();
        a.trades += static_cast<std::uint64_t>(trades);
        for (const Trade &trade : result.trades) {
            a.tradedQuantity += static_cast<std::uint64_t>(trade.quantity);
        }
        if (trades > 0) { ++a.eventsWithTrades; }
        if (trades > a.maxTradesPerEvent) { a.maxTradesPerEvent = trades; }

        const std::size_t active = book.activeOrderCount();
        const std::size_t levels = book.priceLevelCount();
        a.activeOrdersSum += static_cast<std::uint64_t>(active);
        a.priceLevelsSum += static_cast<std::uint64_t>(levels);
        if (active > a.maxActiveOrders) { a.maxActiveOrders = active; }
        if (levels > a.maxPriceLevels) { a.maxPriceLevels = levels; }
        if (active == 0) { ++a.emptyBookEvents; }
    }
    a.finalActiveOrders = book.activeOrderCount();
    a.finalPriceLevels = book.priceLevelCount();
    return a;
}

// --- CSV ------------------------------------------------------------------

// RFC 4180 quoting: fields containing a comma, quote, CR or LF are quoted and
// inner quotes doubled.
std::string csvEscape(const std::string &field);

std::string csvLine(const std::vector<std::string> &fields);

// Fixed-point with the given decimals; for doubles in CSV cells.
std::string formatDouble(double value, int decimals = 4);

// Writes header + rows to path (overwriting). Creates the parent directory if
// needed. Throws std::runtime_error if the file cannot be written, or
// std::invalid_argument if a row's width differs from the header's.
void writeCsv(const std::string &path, const std::vector<std::string> &header,
              const std::vector<std::vector<std::string>> &rows);

}  // namespace bench
