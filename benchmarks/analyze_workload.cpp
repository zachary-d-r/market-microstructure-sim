// Workload characterisation: replays one generated workload through
// OrderBook (StandardStorage) and/or OptimizedOrderBook (PooledStorage) and
// reports, separately for the initial-population phase and the measured
// phase, event proportions, acceptance and rejection per event type, matching
// activity, and book depth (resting orders and price levels after each
// event). Not a timing benchmark. See docs/benchmarks.md.

#include "bench_support.hpp"
#include "optimized_order_book.hpp"
#include "order_book.hpp"
#include "event_generator.hpp"

#include <cstddef>
#include <cstdint>
#include <exception>
#include <iomanip>
#include <iostream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace {

double percent(std::uint64_t part, std::uint64_t whole) {
    return whole == 0 ? 0.0 : 100.0 * static_cast<double>(part) / static_cast<double>(whole);
}

double average(std::uint64_t sum, std::uint64_t count) {
    return count == 0 ? 0.0 : static_cast<double>(sum) / static_cast<double>(count);
}

void printTypeLine(const std::string &label, std::uint64_t count, std::uint64_t rejected, std::uint64_t events) {
    std::cout << std::left << std::setw(16) << label << std::right << std::setw(10) << count << "  ("
              << std::setw(8) << percent(count, events) << "%)   rejected " << rejected << " ("
              << percent(rejected, count) << "%)\n";
}

void printAnalysis(const std::string &title, const bench::WorkloadAnalysis &a) {
    std::cout << "\n=== " << title << " ===\n";
    std::cout << "Events:                 " << a.events << '\n';
    std::cout << "Resting orders at start: " << a.startActiveOrders << " (" << a.startPriceLevels
              << " price levels)\n";

    std::cout << "\n--- Event distribution (share of all events, rejections within type) ---\n";
    printTypeLine("Limit orders:", a.limitSubmits, a.limitRejected, a.events);
    printTypeLine("Market orders:", a.marketSubmits, a.marketRejected, a.events);
    printTypeLine("Cancellations:", a.cancels, a.cancelRejected, a.events);
    printTypeLine("Modifications:", a.modifies, a.modifyRejected, a.events);
    std::cout << "Total rejected:  " << a.rejected() << " (" << percent(a.rejected(), a.events) << "%)\n";

    std::cout << "\n--- Book depth (after each event) ---\n";
    std::cout << "Average active orders:  " << average(a.activeOrdersSum, a.events) << '\n';
    std::cout << "Maximum active orders:  " << a.maxActiveOrders << '\n';
    std::cout << "Average price levels:   " << average(a.priceLevelsSum, a.events) << '\n';
    std::cout << "Maximum price levels:   " << a.maxPriceLevels << '\n';
    std::cout << "Empty book events:      " << a.emptyBookEvents << " (" << percent(a.emptyBookEvents, a.events)
              << "%)\n";
    std::cout << "Final active orders:    " << a.finalActiveOrders << '\n';
    std::cout << "Final price levels:     " << a.finalPriceLevels << '\n';

    std::cout << "\n--- Matching activity ---\n";
    std::cout << "Total trades:           " << a.trades << '\n';
    std::cout << "Traded quantity:        " << a.tradedQuantity << '\n';
    std::cout << "Average trades/event:   " << average(a.trades, a.events) << '\n';
    std::cout << "Maximum trades/event:   " << a.maxTradesPerEvent << '\n';
    std::cout << "Events producing trades: " << a.eventsWithTrades << " (" << percent(a.eventsWithTrades, a.events)
              << "%)\n";
}

// One CSV row per metric: book, capacity, seed, phase, events, metric, value.
void addCsvRows(std::vector<std::vector<std::string>> &rows, const std::string &bookName,
                const std::string &capacity, const GeneratorConfig &workload, const std::string &phase,
                const bench::WorkloadAnalysis &a) {
    const std::vector<std::pair<std::string, std::string>> metrics = {
        {"start_active_orders", std::to_string(a.startActiveOrders)},
        {"start_price_levels", std::to_string(a.startPriceLevels)},
        {"limit_submits", std::to_string(a.limitSubmits)},
        {"market_submits", std::to_string(a.marketSubmits)},
        {"cancels", std::to_string(a.cancels)},
        {"modifies", std::to_string(a.modifies)},
        {"limit_pct", bench::formatDouble(percent(a.limitSubmits, a.events))},
        {"market_pct", bench::formatDouble(percent(a.marketSubmits, a.events))},
        {"cancel_pct", bench::formatDouble(percent(a.cancels, a.events))},
        {"modify_pct", bench::formatDouble(percent(a.modifies, a.events))},
        {"limit_rejected", std::to_string(a.limitRejected)},
        {"market_rejected", std::to_string(a.marketRejected)},
        {"cancel_rejected", std::to_string(a.cancelRejected)},
        {"modify_rejected", std::to_string(a.modifyRejected)},
        {"rejected_total", std::to_string(a.rejected())},
        {"avg_active_orders", bench::formatDouble(average(a.activeOrdersSum, a.events))},
        {"max_active_orders", std::to_string(a.maxActiveOrders)},
        {"avg_price_levels", bench::formatDouble(average(a.priceLevelsSum, a.events))},
        {"max_price_levels", std::to_string(a.maxPriceLevels)},
        {"empty_book_events", std::to_string(a.emptyBookEvents)},
        {"final_active_orders", std::to_string(a.finalActiveOrders)},
        {"final_price_levels", std::to_string(a.finalPriceLevels)},
        {"trades", std::to_string(a.trades)},
        {"traded_quantity", std::to_string(a.tradedQuantity)},
        {"events_with_trades", std::to_string(a.eventsWithTrades)},
        {"max_trades_per_event", std::to_string(a.maxTradesPerEvent)},
    };
    for (const std::pair<std::string, std::string> &metric : metrics) {
        rows.push_back({bookName, capacity, std::to_string(workload.seed), phase, std::to_string(a.events),
                        metric.first, metric.second});
    }
}

// Initial phase on a fresh book, then the measured phase on the same book, so
// the measured depth statistics start from the populated book and exclude
// the population itself. The initial phase is skipped when it is empty.
template <typename Book>
void analyzeBook(std::vector<std::vector<std::string>> &rows, Book &book, const std::string &title,
                 const std::string &bookName, const std::string &capacity, const GeneratorConfig &config,
                 const GeneratedWorkload &workload) {
    if (!workload.initialEvents.empty()) {
        const bench::WorkloadAnalysis initial = bench::analyzeWorkload(book, workload.initialEvents);
        printAnalysis(title + ": initial population", initial);
        addCsvRows(rows, bookName, capacity, config, "initial", initial);
    }
    const bench::WorkloadAnalysis measured = bench::analyzeWorkload(book, workload.measuredEvents);
    printAnalysis(title + ": measured events", measured);
    addCsvRows(rows, bookName, capacity, config, "measured", measured);
}

}  // namespace

int main(int argc, char *argv[]) {
    try {
        const std::vector<std::string> args(argv + 1, argv + argc);
        const bench::BenchmarkOptions options = bench::parseOptions(args);
        if (options.showHelp) {
            std::cout << bench::usage(argv[0]);
            return 0;
        }

        const GeneratedWorkload workload = bench::generateWorkload(options.workload);
        if (workload.measuredEvents.empty()) { throw std::runtime_error("Empty event stream"); }
        const std::size_t capacity = bench::effectivePoolCapacity(options);

        std::cout << std::fixed << std::setprecision(4);
        std::cout << "\n=== WORKLOAD CONFIGURATION ===\n";
        std::cout << "Workload:      " << bench::describeWorkload(options.workload) << '\n';
        std::cout << "Initial events: " << workload.initialEvents.size() << '\n';
        std::cout << "Measured events: " << workload.measuredEvents.size() << '\n';
        std::cout << "Pool capacity: " << capacity << '\n';

        std::vector<std::vector<std::string>> rows;
        if (options.runStandard) {
            OrderBook book;
            analyzeBook(rows, book, "OrderBook (StandardStorage)", "standard", "", options.workload, workload);
        }
        if (options.runPooled) {
            OptimizedOrderBook book(std::in_place, capacity);
            analyzeBook(rows, book, "OptimizedOrderBook (PooledStorage, capacity " + std::to_string(capacity) + ")",
                        "pooled", std::to_string(capacity), options.workload, workload);
        }

        if (!options.csvPath.empty()) {
            bench::writeCsv(options.csvPath, {"book", "capacity", "seed", "phase", "events", "metric", "value"},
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
