#include "order_book.hpp"
#include "replay_engine.hpp"
#include "csv_parser.hpp"

#include <iostream>
#include <string>
#include <vector>
#include <optional>
#include <exception>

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

int main(int argc, char *argv[]) {
    if (argc != 2) {
        std::cerr << "Usage: " << argv[0] << " <events.csv>\n";
        return 1;
    }

    const std::string filename = argv[1];

    try {
        OrderBook orderBook;
        ReplayEngine replayEngine;

        std::vector<Event> events = parse(filename);
        ReplayResult result = replayEngine.replay(orderBook, events);

        if (!result.streamValidity) {
            std::cerr << "Error: Invalid event sequence ordering.\n";
            return 1;
        }

        std::cout << "================================\n";
        std::cout << " Market Microstructure Simulator\n";
        std::cout << "================================\n\n";

        std::cout << "Input file:       " << filename << '\n';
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
    catch (const std::exception &error) {
        std::cerr << "Error: " << error.what() << '\n';
        return 1;
    }
}