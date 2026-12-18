#pragma once

#include "types.hpp"
#include <string>


std::vector<Event> parse(const std::string &filename);
std::vector<std::string> splitRow(const std::string &line);

EventType parseEventType(const std::string &field);
Side parseSide(const std::string &field);
OrderType parseOrderType(const std::string &field);
template <typename T>
T parseNumber(const std::string &field);
Event parseEvent(const std::vector<std::string> &fields);