#include "csv_parser.hpp"

#include <stdexcept>
#include <iostream>
#include <fstream>
#include <sstream>
#include <charconv>


EventType parseEventType(const std::string &field) {
    if (field == "SUBMIT") { return EventType::Submit; }
    if (field == "CANCEL") { return EventType::Cancel; }
    if (field == "MODIFY") { return EventType::Modify; }

    throw std::runtime_error("Invalid event type: " + field);
}

Side parseSide(const std::string &field) {
    if (field == "BUY") { return Side::Buy; }
    if (field == "SELL") { return Side::Sell; }

    throw std::runtime_error("Invalid side: " + field);
}

OrderType parseOrderType(const std::string &field) {
    if (field == "LIMIT") { return OrderType::Limit; }
    if (field == "MARKET") { return OrderType::Market; }

    throw std::runtime_error("Invalid order type: " + field);
}

template <typename T>
T parseNumber(const std::string &field) {
    T parsedValue = 0;
    std::from_chars_result result = std::from_chars(field.data(), field.data() + field.size(), parsedValue);

    if (result.ec != std::errc() || result.ptr != field.data() + field.size()) {
        throw std::runtime_error("Invalid numerical field: " + field);
    }

    return parsedValue;
}

std::vector<std::string> splitRow(const std::string &line) {
    std::vector<std::string> fieldList;
    std::stringstream stream(line);
    std::string field;

    while (std::getline(stream, field, ',')) {
        fieldList.push_back(field);
    }

    if (!line.empty() && line.back() == ',') { fieldList.push_back(""); }

    return fieldList;
}

Event parseEvent(const std::vector<std::string> &fields) {
    if (fields.size() != 7) {
        throw std::runtime_error("Expected exactly 7 CSV fields");
    }

    Event event{};

    event.sequenceNumber = parseNumber<SequenceNumber>(fields[0]);
    event.eventType = parseEventType(fields[1]);
    event.order.id = parseNumber<OrderId>(fields[2]);

    switch (event.eventType) {
        case EventType::Submit:
            event.order.side = parseSide(fields[3]);
            event.order.orderType = parseOrderType(fields[4]);
            event.order.price = parseNumber<Price>(fields[5]);
            event.order.quantity = parseNumber<Quantity>(fields[6]);
            break;

        case EventType::Modify:
            if (!fields[3].empty() || !fields[4].empty()) {
                throw std::runtime_error(
                    "MODIFY must not specify side or order type"
                );
            }

            event.order.price = parseNumber<Price>(fields[5]);
            event.order.quantity = parseNumber<Quantity>(fields[6]);
            break;

        case EventType::Cancel:
            if (!fields[3].empty() || !fields[4].empty() ||
                !fields[5].empty() || !fields[6].empty()) {
                throw std::runtime_error(
                    "CANCEL must only specify sequence, event type, and order ID"
                );
            }
            break;

        default:
            throw std::runtime_error("Invalid event type");
    }

    return event;
}

std::vector<Event> parse(const std::string &filename) {
    std::ifstream file(filename);

    if (!file.is_open()) {
        throw std::runtime_error("Could not open CSV file: " + filename);
    }

    std::vector<Event> events;
    std::string header;
    std::string line;
    std::size_t lineNumber = 1;

    if (!std::getline(file, header)) {
        throw std::runtime_error("Missing CSV header");
    }

    // Handle Windows-style line endings.
    if (!header.empty() && header.back() == '\r') {
        header.pop_back();
    }

    const std::string expectedHeader =
        "sequence,event_type,order_id,side,order_type,price,quantity";

    if (header != expectedHeader) {
        throw std::runtime_error("Invalid CSV header");
    }

    while (std::getline(file, line)) {
        ++lineNumber;

        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }

        try {
            std::vector<std::string> fields = splitRow(line);
            Event event = parseEvent(fields);
            events.push_back(event);
        }
        catch (const std::runtime_error &error) {
            throw std::runtime_error(
                "CSV parsing error at line " +
                std::to_string(lineNumber) + ": " +
                error.what()
            );
        }
    }

    if (file.bad() || !file.eof()) {
        throw std::runtime_error("Error while reading CSV file");
    }

    if (events.empty()) {
        throw std::runtime_error("CSV file contains no events");
    }

    return events;
}