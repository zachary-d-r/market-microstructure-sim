// Per-event latency benchmark for OrderBook (StandardStorage) and/or
// OptimizedOrderBook (PooledStorage).
//
// One generated workload is used for every run. Each run constructs a fresh
// book and replays the initial-population events into it untimed; then each
// measured event's processEvent call is timed individually with steady_clock. The clock's own
// overhead is measured and reported separately (not subtracted). Warm-up runs
// are discarded; the last run's samples are reported. Book construction is
// outside the timed region. See docs/benchmarks.md.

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

using Clock = std::chrono::steady_clock;

std::vector<double> measureClockOverhead(
    std::size_t iterations
) {
    std::vector<double> measurements;
    measurements.reserve(iterations);

    for (std::size_t i = 0; i < iterations; i++) {
        Clock::time_point start = Clock::now();
        Clock::time_point end = Clock::now();

        std::chrono::duration<double, std::nano> elapsed =
            end - start;

        measurements.push_back(elapsed.count());
    }

    return measurements;
}

struct LatencyRun {
    std::vector<double> measurements;
    std::uint64_t rejected = 0;
};

template <typename Book>
LatencyRun measureEventLatency(
    Book &orderBook,
    const std::vector<Event> &events
) {
    ReplayEngine replayEngine;

    LatencyRun run;
    run.measurements.reserve(events.size());

    for (const Event &event : events) {
        Clock::time_point start = Clock::now();

        OrderResult result =
            replayEngine.processEvent(orderBook, event);

        Clock::time_point end = Clock::now();

        if (!result.orderAccepted) {
            run.rejected++;
        }

        std::chrono::duration<double, std::nano> elapsed =
            end - start;

        run.measurements.push_back(elapsed.count());
    }

    return run;
}

LatencyRun runStandard(const GeneratedWorkload &workload) {
    OrderBook orderBook;
    bench::populateBook(orderBook, workload.initialEvents);  // untimed
    return measureEventLatency(orderBook, workload.measuredEvents);
}

LatencyRun runPooled(const GeneratedWorkload &workload, std::size_t capacity) {
    OptimizedOrderBook orderBook(std::in_place, capacity);
    bench::populateBook(orderBook, workload.initialEvents);  // untimed
    return measureEventLatency(orderBook, workload.measuredEvents);
}

const std::vector<double> kPercentiles = {50, 90, 95, 99, 99.9, 99.99};

// Prints a summary and returns the CSV fields for it:
// samples, mean, median, min, max, stddev, then each percentile.
std::vector<std::string> printLatencySummary(
    const std::string &name,
    const std::vector<double> &measurements
) {
    statistics::SummaryStatistics summary =
        statistics::summarize(measurements);

    std::vector<double> percentileValues =
        statistics::percentiles(measurements, kPercentiles);

    std::cout << "\n========== " << name
              << " ==========\n\n";

    std::cout << "Samples:         "
              << measurements.size() << '\n';

    std::cout << "Mean:            "
              << summary.mean << " ns\n";

    std::cout << "Median:          "
              << summary.median << " ns\n";

    std::cout << "Minimum:         "
              << summary.min << " ns\n";

    std::cout << "Maximum:         "
              << summary.max << " ns\n";

    std::cout << "Std. deviation:  "
              << summary.standardDeviation << " ns\n";

    std::cout << "\nPercentiles:\n";

    for (std::size_t i = 0; i < kPercentiles.size(); i++) {
        std::cout << "  p"
                  << std::defaultfloat
                  << std::setprecision(6)
                  << kPercentiles[i]
                  << ": "
                  << std::fixed
                  << std::setprecision(4)
                  << percentileValues[i]
                  << " ns\n";
    }

    std::vector<std::string> fields = {
        std::to_string(measurements.size()), bench::formatDouble(summary.mean),
        bench::formatDouble(summary.median), bench::formatDouble(summary.min),
        bench::formatDouble(summary.max), bench::formatDouble(summary.standardDeviation)};
    for (double value : percentileValues) { fields.push_back(bench::formatDouble(value)); }
    return fields;
}

int main(int argc, char *argv[]) {
    try {
        const std::vector<std::string> args(argv + 1, argv + argc);
        const bench::BenchmarkOptions options = bench::parseOptions(args);
        if (options.showHelp) {
            std::cout << bench::usage(argv[0]);
            return 0;
        }

        const GeneratedWorkload workload = bench::generateWorkload(options.workload);
        const std::vector<Event> &events = workload.measuredEvents;
        if (events.size() < 2) { throw std::invalid_argument("--events must be at least 2"); }
        const std::size_t capacity = bench::effectivePoolCapacity(options);

        constexpr std::size_t clockIterations = 1'000'000;

        // Warm up the clock measurement path.
        measureClockOverhead(10'000);

        // Warm up the matching engine(s).
        for (int i = 0; i < options.warmupRuns; i++) {
            if (options.runStandard) { runStandard(workload); }
            if (options.runPooled) { runPooled(workload, capacity); }
        }

        // Collect measurements.
        std::vector<double> clockMeasurements =
            measureClockOverhead(clockIterations);

        LatencyRun standardRun;
        LatencyRun pooledRun;
        if (options.runStandard) { standardRun = runStandard(workload); }
        if (options.runPooled) { pooledRun = runPooled(workload, capacity); }

        // Report results outside the timed regions.
        std::cout << std::fixed << std::setprecision(4);

        std::cout << "========== LATENCY BENCHMARK ==========\n\n";
        std::cout << "Workload:      " << bench::describeWorkload(options.workload) << '\n';
        std::cout << "Initial events:" << ' ' << workload.initialEvents.size() << " (untimed)\n";
        std::cout << "Events:        " << events.size() << '\n';
        std::cout << "Pool capacity: " << capacity << '\n';
        std::cout << "Warmup runs:   " << options.warmupRuns << '\n';

        std::vector<std::vector<std::string>> rows;
        const std::string seed = std::to_string(options.workload.seed);
        const std::string eventCount = std::to_string(events.size());
        const std::string initialDepth = std::to_string(workload.initialEvents.size());

        std::vector<std::string> clockFields = printLatencySummary("CLOCK OVERHEAD", clockMeasurements);
        std::vector<std::string> clockRow = {"clock", "", seed, initialDepth, eventCount, "0"};
        clockRow.insert(clockRow.end(), clockFields.begin(), clockFields.end());
        rows.push_back(clockRow);

        if (options.runStandard) {
            std::vector<std::string> fields =
                printLatencySummary("EVENT LATENCY: OrderBook (StandardStorage)", standardRun.measurements);
            std::cout << "Rejected:        " << standardRun.rejected << '\n';
            std::vector<std::string> row = {"standard", "", seed, initialDepth, eventCount,
                                             std::to_string(standardRun.rejected)};
            row.insert(row.end(), fields.begin(), fields.end());
            rows.push_back(row);
        }
        if (options.runPooled) {
            std::vector<std::string> fields =
                printLatencySummary("EVENT LATENCY: OptimizedOrderBook (PooledStorage)", pooledRun.measurements);
            std::cout << "Rejected:        " << pooledRun.rejected << '\n';
            std::vector<std::string> row = {"pooled", std::to_string(capacity), seed, initialDepth, eventCount,
                                            std::to_string(pooledRun.rejected)};
            row.insert(row.end(), fields.begin(), fields.end());
            rows.push_back(row);
        }
        if (options.runStandard && options.runPooled && standardRun.rejected != pooledRun.rejected) {
            std::cout << "\nWARNING: the books rejected different numbers of events, so the latencies\n"
                      << "         are not comparable. Increase --capacity (see docs/pooled_storage.md).\n";
        }

        if (!options.csvPath.empty()) {
            bench::writeCsv(options.csvPath,
                            {"book", "capacity", "seed", "initial_depth", "events", "rejected", "samples", "mean_ns", "median_ns",
                             "min_ns", "max_ns", "stddev_ns", "p50_ns", "p90_ns", "p95_ns", "p99_ns", "p99_9_ns",
                             "p99_99_ns"},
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
