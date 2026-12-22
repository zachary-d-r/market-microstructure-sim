#include "order_book.hpp"
#include "event_generator.hpp"
#include "replay_engine.hpp"

#include <algorithm>
#include <cstdint>
#include <iomanip>
#include <iostream>
#include <stdexcept>
#include <vector>

int main() {
    GeneratorConfig config;
    EventGenerator generator(config);

    std::vector<Event> events = generator.generateEvents();

    OrderBook orderBook;
    ReplayEngine replayEngine;

    std::uint64_t limitOrders = 0;
    std::uint64_t marketOrders = 0;
    std::uint64_t cancellations = 0;
    std::uint64_t modifications = 0;

    std::uint64_t totalTrades = 0;
    std::uint64_t eventsWithTrades = 0;
    std::uint64_t emptyBookEvents = 0;

    std::uint64_t totalActiveOrders = 0;
    std::uint64_t totalPriceLevels = 0;

    std::size_t maxActiveOrders = 0;
    std::size_t maxPriceLevels = 0;
    std::size_t maxTradesPerEvent = 0;

    for (const Event &event : events) {

        // Record the event type
        switch (event.eventType) {
            case EventType::Submit:
                if (event.order.orderType == OrderType::Limit) {
                    limitOrders++;
                }
                else {
                    marketOrders++;
                }
                break;

            case EventType::Cancel:
                cancellations++;
                break;

            case EventType::Modify:
                modifications++;
                break;

            default:
                throw std::runtime_error("Unknown event type");
        }

        // Process the event
        OrderResult result =
            replayEngine.processEvent(orderBook, event);

        if (!result.orderAccepted) {
            throw std::runtime_error("Generated event rejected");
        }

        // Observe the current book state
        std::size_t activeOrders = orderBook.activeOrderCount();
        std::size_t priceLevels = orderBook.priceLevelCount();
        std::size_t trades = result.trades.size();

        totalActiveOrders += activeOrders;
        totalPriceLevels += priceLevels;
        totalTrades += trades;

        maxActiveOrders = std::max(maxActiveOrders, activeOrders);
        maxPriceLevels = std::max(maxPriceLevels, priceLevels);
        maxTradesPerEvent = std::max(maxTradesPerEvent, trades);

        if (activeOrders == 0) {
            emptyBookEvents++;
        }

        if (trades > 0) {
            eventsWithTrades++;
        }
    }

    if (events.empty()) {
        throw std::runtime_error("Empty event stream");
    }

    double eventCount = static_cast<double>(events.size());

    std::cout << std::fixed << std::setprecision(4);

    std::cout << "\n=== WORKLOAD CONFIGURATION ===\n";
    std::cout << "Seed: " << config.seed << '\n';
    std::cout << "Events: " << events.size() << '\n';

    std::cout << "\n=== EVENT DISTRIBUTION ===\n";

    std::cout << "Limit orders: " << limitOrders
              << " (" << 100.0 * limitOrders / eventCount
              << "%)\n";

    std::cout << "Market orders: " << marketOrders
              << " (" << 100.0 * marketOrders / eventCount
              << "%)\n";

    std::cout << "Cancellations: " << cancellations
              << " (" << 100.0 * cancellations / eventCount
              << "%)\n";

    std::cout << "Modifications: " << modifications
              << " (" << 100.0 * modifications / eventCount
              << "%)\n";

    std::cout << "\n=== ORDER BOOK DEPTH ===\n";

    std::cout << "Average active orders: "
              << totalActiveOrders / eventCount << '\n';

    std::cout << "Maximum active orders: "
              << maxActiveOrders << '\n';

    std::cout << "Average price levels: "
              << totalPriceLevels / eventCount << '\n';

    std::cout << "Maximum price levels: "
              << maxPriceLevels << '\n';

    std::cout << "Empty book events: "
              << emptyBookEvents << '\n';

    std::cout << "Empty book percentage: "
              << 100.0 * emptyBookEvents / eventCount
              << "%\n";

    std::cout << "\n=== MATCHING ACTIVITY ===\n";

    std::cout << "Total trades: " << totalTrades << '\n';

    std::cout << "Average trades per event: "
              << totalTrades / eventCount << '\n';

    std::cout << "Maximum trades per event: "
              << maxTradesPerEvent << '\n';

    std::cout << "Events producing trades: "
              << eventsWithTrades << '\n';

    std::cout << "Percentage producing trades: "
              << 100.0 * eventsWithTrades / eventCount
              << "%\n";

    return 0;
}