#include "order_book.hpp"
#include "replay_engine.hpp"
#include "event_generator.hpp"
#include "statistics.hpp"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <iomanip>
#include <iostream>
#include <stdexcept>
#include <string>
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

std::vector<double> measureEventLatency(
    const std::vector<Event> &events
) {
    OrderBook orderBook;
    ReplayEngine replayEngine;

    std::vector<double> measurements;
    measurements.reserve(events.size());

    for (const Event &event : events) {
        Clock::time_point start = Clock::now();

        OrderResult result =
            replayEngine.processEvent(orderBook, event);

        Clock::time_point end = Clock::now();

        if (!result.orderAccepted) {
            throw std::logic_error(
                "Generated event was rejected"
            );
        }

        std::chrono::duration<double, std::nano> elapsed =
            end - start;

        measurements.push_back(elapsed.count());
    }

    return measurements;
}

void printLatencySummary(
    const std::string &name,
    const std::vector<double> &measurements
) {
    statistics::SummaryStatistics summary =
        statistics::summarize(measurements);

    const std::vector<double> ps = {
        50, 90, 95, 99, 99.9, 99.99
    };

    std::vector<double> percentileValues =
        statistics::percentiles(measurements, ps);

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

    for (std::size_t i = 0; i < ps.size(); i++) {
        std::cout << "  p"
                  << std::defaultfloat
                  << std::setprecision(6)
                  << ps[i]
                  << ": "
                  << std::fixed
                  << std::setprecision(4)
                  << percentileValues[i]
                  << " ns\n";
    }
}

int main() {
    GeneratorConfig config{};
    EventGenerator generator(config);

    const std::vector<Event> events =
        generator.generateEvents();

    constexpr std::size_t clockIterations = 1'000'000;
    constexpr int warmupRuns = 2;

    // Warm up the clock measurement path.
    measureClockOverhead(10'000);

    // Warm up the matching engine.
    for (int i = 0; i < warmupRuns; i++) {
        measureEventLatency(events);
    }

    // Collect measurements.
    std::vector<double> clockMeasurements =
        measureClockOverhead(clockIterations);

    std::vector<double> eventMeasurements =
        measureEventLatency(events);

    // Report results outside the timed regions.
    std::cout << std::fixed << std::setprecision(4);

    std::cout << "========== LATENCY BENCHMARK ==========\n\n";
    std::cout << "Seed:          " << config.seed << '\n';
    std::cout << "Events:        " << events.size() << '\n';
    std::cout << "Warmup runs:   " << warmupRuns << '\n';

    printLatencySummary(
        "CLOCK OVERHEAD",
        clockMeasurements
    );

    printLatencySummary(
        "EVENT LATENCY",
        eventMeasurements
    );

    return 0;
}