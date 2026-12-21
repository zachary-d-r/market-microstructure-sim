// The generator will produce a std::vector<Event> containing potentially millions of events using a seeded random number generator.
#pragma once

#include "types.hpp"
#include "active_order_set.hpp"
#include "order_book.hpp"
#include "replay_engine.hpp"
#include <list>
#include <map>
#include <unordered_map>
#include <iterator>
#include <optional>
#include <random>


struct GeneratorConfig {
    std::uint32_t seed = 42;
    std::uint64_t events = 1'000'000;

    std::uint8_t limitWeight = 40;
    std::uint8_t cancellationWeight = 30;
    std::uint8_t modificationWeight = 10;
    std::uint8_t marketWeight = 20;

    std::uint8_t buyProbability = 50;

    Price minPrice = 9'900;
    Price maxPrice = 10'100;

    Quantity minQuantity = 1;
    Quantity maxQuantity = 100;
};

class EventGenerator {
private:
    GeneratorConfig config;
    ActiveOrderSet activeOrderSet;
    OrderId orderIdCounter = 0;
    SequenceNumber sequenceNumberCounter = 0;
    OrderBook orderBook;
    std::mt19937 generator;
    bool hasGenerated = false;

    std::discrete_distribution<int> eventTypeDistribution;
    std::bernoulli_distribution sideDistribution;
    std::uniform_int_distribution<Price> priceDistribution;
    std::uniform_int_distribution<Quantity> quantityDistribution;

    Event generateSubmission(OrderType orderType);
    Event generateCancellation();
    Event generateModification();
    void synchronize(const Event &event, const OrderResult &result);

    static GeneratorConfig validateConfig(const GeneratorConfig &conf);

public:
    EventGenerator(GeneratorConfig conf);
    std::vector<Event> generateEvents();

};