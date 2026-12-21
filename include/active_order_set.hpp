#pragma once

#include "types.hpp"
#include <list>
#include <map>
#include <unordered_map>
#include <iterator>
#include <optional>
#include <random>
#include <vector>


class ActiveOrderSet {
private:
    std::vector<OrderId> activeIds;
    std::unordered_map<OrderId, std::size_t> idToIndex;

public:
    bool insert(OrderId id);
    bool remove(OrderId id);
    bool contains(OrderId id) const;
    bool empty() const;
    std::size_t size() const;
    std::optional<OrderId> randomId(std::mt19937 &generator) const;
};