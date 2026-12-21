#include <chrono>
#include <iostream>
#include <vector>
#include <iomanip>
#include "types.hpp"
#include "order_book.hpp"
#include "replay_engine.hpp"
#include "event_generator.hpp"

struct BenchmarkResult {
    double elapsedSeconds;
    double throughput;
    double averageTimeNs;
};

BenchmarkResult runBenchmark(const std::vector<Event> &events) {
    OrderBook orderBook;
    ReplayEngine replayEngine;

    std::uint64_t processedEvents = 0;
    std::uint64_t acceptedEvents = 0;

    std::chrono::steady_clock::time_point start =
        std::chrono::steady_clock::now();

    for (const Event &event : events) {
        OrderResult result = replayEngine.processEvent(orderBook, event);

        if (!result.orderAccepted) {
            throw std::logic_error("Generated event was rejected");
        }

        acceptedEvents++;
        processedEvents++;
    }

    std::chrono::steady_clock::time_point end =
        std::chrono::steady_clock::now();

    std::chrono::duration<double> elapsed = end - start;
    std::chrono::duration<double, std::nano> elapsedNs = end - start;

    if (processedEvents == 0 || elapsed.count() <= 0.0) {
        throw std::logic_error("Invalid benchmark measurement");
    }

    if (processedEvents != events.size() ||
        acceptedEvents != events.size()) {
        throw std::logic_error("Benchmark validation failed");
    }

    BenchmarkResult result{};

    result.elapsedSeconds = elapsed.count();
    result.throughput = static_cast<double>(processedEvents) / elapsed.count();
    result.averageTimeNs = elapsedNs.count() / static_cast<double>(processedEvents);

    return result;
}

int main() {
    GeneratorConfig config{};
    EventGenerator generator(config);

    std::vector<Event> events = generator.generateEvents();

    constexpr int warmupRuns = 2;
    constexpr int measuredRuns = 10;

    std::vector<BenchmarkResult> results;
    results.reserve(measuredRuns);

    for (int i = 0; i < warmupRuns; i++) {
        runBenchmark(events);
    }

    for (int i = 0; i < measuredRuns; i++) {
        results.push_back(runBenchmark(events));
    }

    std::cout << std::fixed << std::setprecision(4);

    std::cout << std::fixed << std::setprecision(4);

    std::cout << "========== ORDER BOOK BENCHMARK ==========\n\n";
    std::cout << "Seed:             " << config.seed << '\n';
    std::cout << "Events per run:   " << events.size() << '\n';
    std::cout << "Warmup runs:      " << warmupRuns << '\n';
    std::cout << "Measured runs:    " << measuredRuns << "\n\n";

    for (std::size_t i = 0; i < results.size(); i++) {
        const BenchmarkResult &result = results[i];

        std::cout << "Run " << i + 1 << ":\n";
        std::cout << "  Elapsed time:   " << result.elapsedSeconds << " seconds\n";
        std::cout << "  Throughput:     " << result.throughput << " events/sec\n";
        std::cout << "  Average time:   " << result.averageTimeNs << " ns\n\n";
    }
    return 0;
}