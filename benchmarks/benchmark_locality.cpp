#include "statistics.hpp"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <iomanip>
#include <iostream>
#include <list>
#include <stdexcept>
#include <vector>

using Clock = std::chrono::steady_clock;

struct TraversalResult {
    double elapsedNs;
    std::int64_t sum;
};

template <typename Container>
TraversalResult benchmarkTraversal(const Container &container) {
    std::int64_t sum = 0;

    Clock::time_point start = Clock::now();

    for (const int value : container) {
        sum += value;
    }

    Clock::time_point end = Clock::now();

    std::chrono::duration<double, std::nano> elapsed =
        end - start;

    return {elapsed.count(), sum};
}

int main() {
    constexpr std::size_t elementCount = 1'000'000;
    constexpr int warmupRuns = 2;
    constexpr int measuredRuns = 10;

    std::vector<int> vector;
    std::list<int> list;

    vector.reserve(elementCount);

    // Construct both containers outside the timed region.
    for (std::size_t i = 0; i < elementCount; i++) {
        int value = static_cast<int>(i);

        vector.push_back(value);
        list.push_back(value);
    }

    const std::int64_t expectedSum =
        static_cast<std::int64_t>(elementCount) *
        static_cast<std::int64_t>(elementCount - 1) / 2;

    std::vector<double> vectorTimes;
    std::vector<double> listTimes;

    vectorTimes.reserve(measuredRuns);
    listTimes.reserve(measuredRuns);

    for (int i = 0; i < warmupRuns + measuredRuns; i++) {
        TraversalResult vectorResult{};
        TraversalResult listResult{};

        // Alternate execution order to reduce ordering bias.
        if (i % 2 == 0) {
            vectorResult = benchmarkTraversal(vector);
            listResult = benchmarkTraversal(list);
        } else {
            listResult = benchmarkTraversal(list);
            vectorResult = benchmarkTraversal(vector);
        }

        if (vectorResult.sum != expectedSum ||
            listResult.sum != expectedSum) {
            throw std::logic_error("Incorrect sum");
        }

        if (i >= warmupRuns) {
            vectorTimes.push_back(vectorResult.elapsedNs);
            listTimes.push_back(listResult.elapsedNs);
        }
    }

    statistics::SummaryStatistics vectorStats =
        statistics::summarize(vectorTimes);

    statistics::SummaryStatistics listStats =
        statistics::summarize(listTimes);

    const double count = static_cast<double>(elementCount);

    std::cout << std::fixed << std::setprecision(4);

    std::cout << "========== CACHE LOCALITY BENCHMARK ==========\n\n";

    std::cout << "Elements:      " << elementCount << '\n';
    std::cout << "Warmup runs:   " << warmupRuns << '\n';
    std::cout << "Measured runs: " << measuredRuns << '\n';
    std::cout << "Expected sum:  " << expectedSum << '\n';

    std::cout << "\n========== VECTOR ==========\n";
    std::cout << "Mean traversal:   "
              << vectorStats.mean / 1000.0 << " us\n";
    std::cout << "Median traversal: "
              << vectorStats.median / 1000.0 << " us\n";
    std::cout << "Mean per element: "
              << vectorStats.mean / count << " ns\n";
    std::cout << "Std. deviation:   "
              << vectorStats.standardDeviation / 1000.0
              << " us\n";

    std::cout << "\n========== LIST ==========\n";
    std::cout << "Mean traversal:   "
              << listStats.mean / 1000.0 << " us\n";
    std::cout << "Median traversal: "
              << listStats.median / 1000.0 << " us\n";
    std::cout << "Mean per element: "
              << listStats.mean / count << " ns\n";
    std::cout << "Std. deviation:   "
              << listStats.standardDeviation / 1000.0
              << " us\n";

    std::cout << "\n========== COMPARISON ==========\n";

    std::cout << "Vector speedup: "
              << listStats.mean / vectorStats.mean
              << "x\n";

    return 0;
}