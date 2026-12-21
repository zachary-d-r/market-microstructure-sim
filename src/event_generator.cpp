#include "event_generator.hpp"
#include <stdexcept>

GeneratorConfig EventGenerator::validateConfig(const GeneratorConfig &conf) {
    if (conf.minPrice <= 0 || conf.maxPrice < conf.minPrice || 
        conf.minQuantity <= 0 || conf.maxQuantity < conf.minQuantity ||
        conf.limitWeight + conf.marketWeight + conf.modificationWeight + conf.cancellationWeight == 0 ||
        conf.buyProbability > 100) {
            throw std::invalid_argument("Invalid config...");
        }
    return conf;
}

EventGenerator::EventGenerator(GeneratorConfig conf)
    : config(validateConfig(conf)),
      generator(config.seed),
      eventTypeDistribution({
          static_cast<double>(config.limitWeight),
          static_cast<double>(config.cancellationWeight),
          static_cast<double>(config.marketWeight),
          static_cast<double>(config.modificationWeight)
      }),
      sideDistribution(config.buyProbability / 100.0),
      priceDistribution(config.minPrice, config.maxPrice),
      quantityDistribution(config.minQuantity, config.maxQuantity)
{
}

Event EventGenerator::generateSubmission(OrderType orderType) {
    // Increment counters
    EventGenerator::orderIdCounter++;
    EventGenerator::sequenceNumberCounter++;
    
    
    // Create and populate event and order
    Event event{};

    event.eventType = EventType::Submit;
    event.sequenceNumber = EventGenerator::sequenceNumberCounter;

    event.order.id = EventGenerator::orderIdCounter;
    event.order.orderType = orderType;

    event.order.price = orderType == OrderType::Limit ? EventGenerator::priceDistribution(EventGenerator::generator) : 0;
    event.order.quantity = EventGenerator::quantityDistribution(EventGenerator::generator);
    event.order.side = EventGenerator::sideDistribution(EventGenerator::generator) ? Side::Buy : Side::Sell;

    return event;
}

Event EventGenerator::generateCancellation() {
    // Increment counters
    EventGenerator::sequenceNumberCounter++;

    // Create and populate event and order
    Event event{};

    event.eventType = EventType::Cancel;
    event.sequenceNumber = EventGenerator::sequenceNumberCounter;
    event.order.id = EventGenerator::activeOrderSet.randomId(EventGenerator::generator).value();

    return event;
}

Event EventGenerator::generateModification() {
    // Increment counters
    EventGenerator::sequenceNumberCounter++;

    // Create and populate event and order
    Event event{};

    event.eventType = EventType::Modify;
    event.sequenceNumber = EventGenerator::sequenceNumberCounter;

    event.order.id = EventGenerator::activeOrderSet.randomId(EventGenerator::generator).value();
    event.order.price = EventGenerator::priceDistribution(EventGenerator::generator);
    event.order.quantity = EventGenerator::quantityDistribution(EventGenerator::generator);

    return event;
}

void EventGenerator::synchronize(const Event &event, const OrderResult &result) {
    if (!result.orderAccepted) { return; }

    if (EventGenerator::orderBook.containsOrder(event.order.id)) { EventGenerator::activeOrderSet.insert(event.order.id); }
    else { EventGenerator::activeOrderSet.remove(event.order.id); }

    for (const Trade &trade : result.trades) {
        if (!EventGenerator::orderBook.containsOrder(trade.makerOrderId)) { EventGenerator::activeOrderSet.remove(trade.makerOrderId); }
    }
}

std::vector<Event> EventGenerator::generateEvents() {

    if (EventGenerator::hasGenerated) {
        throw std::logic_error("Already used generator...");
    }
    EventGenerator::hasGenerated = true;

    std::vector<Event> events;
    events.reserve(EventGenerator::config.events);

    ReplayEngine replayEngine;

    for (std::uint64_t i = 0; i < EventGenerator::config.events; i++) {

        Event event{};

        int category = EventGenerator::activeOrderSet.empty() ? 0 : eventTypeDistribution(generator);

        switch (category)
        {
        case 0:
            event = generateSubmission(OrderType::Limit);
            break;
        case 1:
            event = generateCancellation();
            break;
        case 2:
            event = generateSubmission(OrderType::Market);
            break;
        case 3:
            event = generateModification();
            break;
        
        default:
            throw std::logic_error("Invalid event category");
        }

        OrderResult result = replayEngine.processEvent(EventGenerator::orderBook, event);

        if (!result.orderAccepted) {
            throw std::logic_error("Generated event was rejected");
        }

        EventGenerator::synchronize(event, result);

        events.push_back(event);
    }

    return events;
}