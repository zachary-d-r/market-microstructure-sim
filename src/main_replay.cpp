#include "order_book.hpp"
#include "optimized_order_book.hpp"
#include "replay_engine.hpp"
#include "csv_parser.hpp"

#include <cstddef>
#include <exception>
#include <iostream>
#include <optional>
#include <string>
#include <utility>
#include <vector>

template <typename T>
void printOptional(const std::string &label,
                   const std::optional<T> &value) {
    std::cout << label;

    if (value.has_value()) {
        std::cout << value.value();
    } else {
        std::cout << "N/A";
    }

    std::cout << '\n';
}

// Replay `events` into `orderBook` and print the summary. Works for both
// OrderBook and OptimizedOrderBook.
template <typename Book>
int runReplay(Book &orderBook, const std::string &filename, const std::string &storageName,
              const std::vector<Event> &events) {
    ReplayEngine replayEngine;
    ReplayResult result = replayEngine.replay(orderBook, events);

    if (!result.streamValidity) {
        std::cerr << "Error: Invalid event sequence ordering.\n";
        return 1;
    }

    std::cout << "================================\n";
    std::cout << " Market Microstructure Simulator\n";
    std::cout << "================================\n\n";

    std::cout << "Input file:       " << filename << '\n';
    std::cout << "Storage:          " << storageName << '\n';
    std::cout << "Events processed: " << result.eventsProcessed << '\n';
    std::cout << "Events accepted:  " << result.eventsAccepted << '\n';
    std::cout << "Events rejected:  "
              << result.eventsProcessed - result.eventsAccepted << '\n';
    std::cout << "Trades generated: " << result.trades.size() << '\n';

    std::cout << "\nFinal Market State\n";
    std::cout << "------------------\n";

    printOptional("Best bid:  ", orderBook.bestBid());
    printOptional("Best ask:  ", orderBook.bestAsk());
    printOptional("Spread:    ", orderBook.spread());
    printOptional("Midprice:  ", orderBook.midprice());

    return 0;
}

// Usage:
//   replay <events.csv>                       standard storage (OrderBook)
//   replay <events.csv> --pooled <capacity>   pooled storage (OptimizedOrderBook)
int main(int argc, char *argv[]) {
    const bool standard = (argc == 2);
    const bool pooled = (argc == 4 && std::string(argv[2]) == "--pooled");
    if (!standard && !pooled) {
        std::cerr << "Usage: " << argv[0] << " <events.csv> [--pooled <capacity>]\n";
        return 1;
    }

    const std::string filename = argv[1];

    try {
        std::vector<Event> events = parse(filename);

        if (standard) {
            OrderBook orderBook;
            return runReplay(orderBook, filename, "standard", events);
        }

        const std::size_t capacity = static_cast<std::size_t>(std::stoull(argv[3]));
        OptimizedOrderBook orderBook(std::in_place, capacity);
        return runReplay(orderBook, filename, "pooled (capacity " + std::to_string(capacity) + ")", events);
    }
    catch (const std::exception &error) {
        std::cerr << "Error: " << error.what() << '\n';
        return 1;
    }
}
