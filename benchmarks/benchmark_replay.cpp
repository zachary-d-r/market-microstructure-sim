// Throughput benchmark: replays one generated workload through
// OrderBook (StandardStorage) and/or OptimizedOrderBook (PooledStorage).
//
// The workload is generated once. Every run constructs a fresh book, replays
// the initial-population events into it, and only then starts the timer for
// the measured events, so every run of every book starts from the identical
// initial book and replays the identical measured stream. Book construction
// (including the pool allocation) and population are outside the timed
// region. Runs alternate which book goes first to reduce ordering bias.
// See docs/benchmarks.md.

#include "bench_support.hpp"
#include "optimized_order_book.hpp"
#include "order_book.hpp"
#include "replay_engine.hpp"
#include "event_generator.hpp"
#include "statistics.hpp"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <iomanip>
#include <iostream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

struct BenchmarkResult {
    double elapsedSeconds;
    double throughput;
    double averageTimeNs;
    std::uint64_t accepted;
    std::uint64_t rejected;
    std::uint64_t trades;
    std::size_t finalActiveOrders;
    std::size_t finalPriceLevels;
};

// Times one replay of `events` into `orderBook`, which must already hold the
// initial population (see runStandard / runPooled).
template <typename Book>
BenchmarkResult runBenchmark(Book &orderBook, const std::vector<Event> &events) {
    ReplayEngine replayEngine;

    std::uint64_t processedEvents = 0;
    std::uint64_t acceptedEvents = 0;
    std::uint64_t trades = 0;

    std::chrono::steady_clock::time_point start =
        std::chrono::steady_clock::now();

    for (const Event &event : events) {
        OrderResult result = replayEngine.processEvent(orderBook, event);

        acceptedEvents += result.orderAccepted ? 1u : 0u;
        trades += static_cast<std::uint64_t>(result.trades.size());
        processedEvents++;
    }

    std::chrono::steady_clock::time_point end =
        std::chrono::steady_clock::now();

    std::chrono::duration<double> elapsed = end - start;
    std::chrono::duration<double, std::nano> elapsedNs = end - start;

    if (processedEvents == 0 || elapsed.count() <= 0.0) {
        throw std::logic_error("Invalid benchmark measurement");
    }

    if (processedEvents != events.size()) {
        throw std::logic_error("Benchmark validation failed");
    }

    BenchmarkResult result{};

    result.elapsedSeconds = elapsed.count();
    result.throughput =
        static_cast<double>(processedEvents) / elapsed.count();

    result.averageTimeNs =
        elapsedNs.count() / static_cast<double>(processedEvents);

    result.accepted = acceptedEvents;
    result.rejected = processedEvents - acceptedEvents;
    result.trades = trades;
    result.finalActiveOrders = orderBook.activeOrderCount();
    result.finalPriceLevels = orderBook.priceLevelCount();

    return result;
}

BenchmarkResult runStandard(const GeneratedWorkload &workload) {
    OrderBook orderBook;
    bench::populateBook(orderBook, workload.initialEvents);  // untimed
    return runBenchmark(orderBook, workload.measuredEvents);
}

BenchmarkResult runPooled(const GeneratedWorkload &workload, std::size_t capacity) {
    OptimizedOrderBook orderBook(std::in_place, capacity);
    bench::populateBook(orderBook, workload.initialEvents);  // untimed
    return runBenchmark(orderBook, workload.measuredEvents);
}

void printSummary(
    const std::string &name,
    const statistics::SummaryStatistics &stats,
    const std::string &unit
) {
    std::cout << '\n' << name << ":\n";
    std::cout << "  Mean:           " << stats.mean
              << ' ' << unit << '\n';

    std::cout << "  Median:         " << stats.median
              << ' ' << unit << '\n';

    std::cout << "  Minimum:        " << stats.min
              << ' ' << unit << '\n';

    std::cout << "  Maximum:        " << stats.max
              << ' ' << unit << '\n';

    std::cout << "  Std. deviation: " << stats.standardDeviation
              << ' ' << unit << '\n';
}

// Prints one book's runs and summary. Returns the median throughput.
double reportBook(const std::string &bookName, const std::vector<BenchmarkResult> &results) {
    std::vector<double> elapsedTimes;
    std::vector<double> throughputs;
    std::vector<double> averageTimes;

    for (const BenchmarkResult &result : results) {
        elapsedTimes.push_back(result.elapsedSeconds * 1000.0);
        throughputs.push_back(result.throughput);
        averageTimes.push_back(result.averageTimeNs);
    }

    std::cout << "\n========== " << bookName << " ==========\n\n";

    for (std::size_t i = 0; i < results.size(); i++) {
        const BenchmarkResult &result = results[i];
        std::cout << "Run " << i + 1 << ": "
                  << result.elapsedSeconds * 1000.0 << " ms, "
                  << result.throughput << " events/sec, "
                  << result.averageTimeNs << " ns/event\n";
    }

    const BenchmarkResult &first = results.front();
    std::cout << "\nAccepted: " << first.accepted
              << "  Rejected: " << first.rejected
              << "  Trades: " << first.trades
              << "  Final resting orders: " << first.finalActiveOrders
              << "  Final price levels: " << first.finalPriceLevels << '\n';

    // summarize() needs at least two observations.
    if (results.size() >= 2) {
        printSummary("Elapsed time", statistics::summarize(elapsedTimes), "ms");
        printSummary("Throughput", statistics::summarize(throughputs), "events/sec");
        printSummary("Average event processing time", statistics::summarize(averageTimes), "ns");
    }

    return statistics::median(throughputs);
}

void addCsvRows(std::vector<std::vector<std::string>> &rows, const std::string &bookName,
                const std::string &capacity, const GeneratorConfig &workload,
                const std::vector<BenchmarkResult> &results) {
    for (std::size_t i = 0; i < results.size(); i++) {
        const BenchmarkResult &r = results[i];
        rows.push_back({bookName, capacity, std::to_string(workload.seed), std::to_string(workload.initialDepth),
                        std::to_string(workload.events), std::to_string(i + 1), bench::formatDouble(r.elapsedSeconds * 1000.0),
                        bench::formatDouble(r.throughput, 2), bench::formatDouble(r.averageTimeNs),
                        std::to_string(r.accepted), std::to_string(r.rejected), std::to_string(r.trades),
                        std::to_string(r.finalActiveOrders), std::to_string(r.finalPriceLevels)});
    }
}

int main(int argc, char *argv[]) {
    try {
        const std::vector<std::string> args(argv + 1, argv + argc);
        const bench::BenchmarkOptions options = bench::parseOptions(args);
        if (options.showHelp) {
            std::cout << bench::usage(argv[0]);
            return 0;
        }
        if (options.measuredRuns < 1) { throw std::invalid_argument("--runs must be at least 1"); }

        const GeneratedWorkload workload = bench::generateWorkload(options.workload);
        const std::vector<Event> &events = workload.measuredEvents;
        if (events.empty()) { throw std::invalid_argument("--events must be at least 1"); }
        const std::size_t capacity = bench::effectivePoolCapacity(options);

        // Warmup runs
        for (int i = 0; i < options.warmupRuns; i++) {
            if (options.runStandard) { runStandard(workload); }
            if (options.runPooled) { runPooled(workload, capacity); }
        }

        // Measured runs, alternating which book goes first
        std::vector<BenchmarkResult> standardResults;
        std::vector<BenchmarkResult> pooledResults;
        for (int i = 0; i < options.measuredRuns; i++) {
            const bool standardFirst = (i % 2 == 0);
            if (options.runStandard && standardFirst) { standardResults.push_back(runStandard(workload)); }
            if (options.runPooled) { pooledResults.push_back(runPooled(workload, capacity)); }
            if (options.runStandard && !standardFirst) { standardResults.push_back(runStandard(workload)); }
        }

        std::cout << std::fixed << std::setprecision(4);

        std::cout << "========== ORDER BOOK THROUGHPUT BENCHMARK ==========\n\n";
        std::cout << "Workload:         " << bench::describeWorkload(options.workload) << '\n';
        std::cout << "Initial events:   " << workload.initialEvents.size() << " (untimed)\n";
        std::cout << "Measured events:  " << events.size() << '\n';
        std::cout << "Pool capacity:    " << capacity << '\n';
        std::cout << "Warmup runs:      " << options.warmupRuns << '\n';
        std::cout << "Measured runs:    " << options.measuredRuns << '\n';

        double standardMedian = 0.0;
        double pooledMedian = 0.0;
        if (options.runStandard) { standardMedian = reportBook("OrderBook (StandardStorage)", standardResults); }
        if (options.runPooled) { pooledMedian = reportBook("OptimizedOrderBook (PooledStorage)", pooledResults); }

        if (options.runStandard && options.runPooled) {
            const BenchmarkResult &s = standardResults.front();
            const BenchmarkResult &p = pooledResults.front();
            const bool sameOutcome = s.accepted == p.accepted && s.rejected == p.rejected && s.trades == p.trades &&
                                     s.finalActiveOrders == p.finalActiveOrders &&
                                     s.finalPriceLevels == p.finalPriceLevels;

            std::cout << "\n========== COMPARISON ==========\n\n";
            std::cout << "Median throughput ratio (pooled / standard): "
                      << pooledMedian / standardMedian << "x\n";
            std::cout << "Identical outcome (accepted, rejected, trades, final depth): "
                      << (sameOutcome ? "yes" : "NO") << '\n';
            if (!sameOutcome) {
                std::cout << "WARNING: the books did different work, so the timings are not comparable.\n"
                          << "         Increase --capacity (see docs/pooled_storage.md).\n";
            }
        }

        if (!options.csvPath.empty()) {
            std::vector<std::vector<std::string>> rows;
            if (options.runStandard) { addCsvRows(rows, "standard", "", options.workload, standardResults); }
            if (options.runPooled) {
                addCsvRows(rows, "pooled", std::to_string(capacity), options.workload, pooledResults);
            }
            bench::writeCsv(options.csvPath,
                            {"book", "capacity", "seed", "initial_depth", "events", "run", "elapsed_ms",
                             "throughput_events_per_sec", "avg_ns_per_event", "accepted", "rejected", "trades",
                             "final_active_orders", "final_price_levels"},
                            rows);
            std::cout << "\nWrote " << rows.size() << " rows to " << options.csvPath << '\n';
        }

        return 0;
    }
    catch (const std::exception &error) {
        std::cerr << "Error: " << error.what() << "\n\n" << bench::usage(argv[0]);
        return 1;
    }
}
