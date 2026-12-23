#include "event_generator.hpp"
#include <stdexcept>

GeneratorConfig EventGenerator::validateConfig(const GeneratorConfig &conf) {
    if (conf.minPrice <= 0 || conf.maxPrice < conf.minPrice || 
        conf.minQuantity <= 0 || conf.maxQuantity < conf.minQuantity ||
        conf.limitWeight + conf.marketWeight + conf.modificationWeight + conf.cancellationWeight == 0 ||
        conf.buyProbability > 100 || conf.minBuyPrice <= 0 || conf.maxBuyPrice < conf.minBuyPrice ||
        conf.minSellPrice <= 0 || conf.maxSellPrice < conf.minSellPrice || conf.maxBuyPrice >= conf.minSellPrice ||
        (conf.initialDepth > 0 && !conf.passivePricing)) {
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
      quantityDistribution(config.minQuantity, config.maxQuantity),
      buyPriceDistribution(config.minBuyPrice, config.maxBuyPrice),
      sellPriceDistribution(config.minSellPrice, config.maxSellPrice),
      belowTargetDistribution({80, 5, 5, 10}),
      withinTargetDistribution({45, 30, 15, 10}),
      aboveTargetDistribution({20, 45, 25, 10})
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

    event.order.side = EventGenerator::sideDistribution(EventGenerator::generator) ? Side::Buy : Side::Sell;
    event.order.price = orderType == OrderType::Limit ? EventGenerator::generatePrice(event.order.side) : 0;
    event.order.quantity = EventGenerator::quantityDistribution(EventGenerator::generator);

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
    Side side = EventGenerator::orderBook.getOrderSide(event.order.id).value();
    event.order.price = EventGenerator::generatePrice(side);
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

GeneratedWorkload EventGenerator::generateEvents() {

    if (EventGenerator::hasGenerated) {
        throw std::logic_error("Already used generator...");
    }
    EventGenerator::hasGenerated = true;
    
    GeneratedWorkload workload;
    workload.initialEvents = generateInitialEvents();
    workload.measuredEvents.reserve(EventGenerator::config.events);

    ReplayEngine replayEngine;

    for (std::uint64_t i = 0; i < EventGenerator::config.events; i++) {

        Event event{};

        int category = sampleEventType();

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

        workload.measuredEvents.push_back(event);
    }

    return workload;
}

Price EventGenerator::generatePrice(Side side) {

    // If passive pricing is disabled, sample from the original priceDistribution
    if (!EventGenerator::config.passivePricing) {
        return EventGenerator::priceDistribution(EventGenerator::generator);
    }

    // If the side is Side::Buy, sample from buyPriceDistribution
    if (side == Side::Buy) {
        return EventGenerator::buyPriceDistribution(EventGenerator::generator);
    }

    // Otherwise sample from sellPriceDistribution
    else {
        return EventGenerator::sellPriceDistribution(EventGenerator::generator);
    }
}

std::vector<Event> EventGenerator::generateInitialEvents() {
    std::vector<Event> events;
    events.reserve(EventGenerator::config.initialDepth);

    ReplayEngine replayEngine;

    for (std::size_t i = 0; i < EventGenerator::config.initialDepth; i++) {
        Event event = EventGenerator::generateSubmission(OrderType::Limit);

        OrderResult result = replayEngine.processEvent(
            EventGenerator::orderBook, event
        );

        if (!result.orderAccepted || !result.trades.empty()) {
            throw std::runtime_error("Invalid initial population event");
        }

        EventGenerator::synchronize(event, result);
        events.push_back(event);
    }

    return events;
}

int EventGenerator::sampleEventType() {

    // Make sure the active order set is not empty
    if (EventGenerator::activeOrderSet.empty()) { return 0; }

    // If config.targetDepth == 0, sample from the original eventTypeDistribution
    if (EventGenerator::config.targetDepth == 0) {
        return EventGenerator::eventTypeDistribution(generator);
    }

    double ratio = static_cast<double>(EventGenerator::activeOrderSet.size()) / static_cast<double>(EventGenerator::config.targetDepth);

    if (ratio < 0.8) { return EventGenerator::belowTargetDistribution(generator); }
    else if (ratio > 1.2) { return EventGenerator::aboveTargetDistribution(generator); }
    else { return EventGenerator::withinTargetDistribution(generator); }
}