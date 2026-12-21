#include "active_order_set.hpp"

bool ActiveOrderSet::insert(OrderId id) {

    if (ActiveOrderSet::idToIndex.contains(id)) { return false; }

    ActiveOrderSet::activeIds.push_back(id);
    ActiveOrderSet::idToIndex.insert({id, ActiveOrderSet::activeIds.size() - 1});

    return true;
}

bool ActiveOrderSet::remove(OrderId id) {

    if (!ActiveOrderSet::idToIndex.contains(id)) { return false; }  // Make sure the id exists

    std::size_t index = ActiveOrderSet::idToIndex.find(id)->second;  // Grab the index of the id
    OrderId lastId = ActiveOrderSet::activeIds[activeIds.size() - 1];  // Grab the id of the last item

    // Swap the element we want to remove with the last element in the active id vector
    ActiveOrderSet::activeIds[index] = lastId;
    ActiveOrderSet::activeIds.pop_back();
    ActiveOrderSet::idToIndex.at(lastId) = index;

    ActiveOrderSet::idToIndex.erase(id);

    return true;

}

bool ActiveOrderSet::contains(OrderId id) const {
    return (ActiveOrderSet::idToIndex.find(id) != ActiveOrderSet::idToIndex.end());
}

bool ActiveOrderSet::empty() const {
    return (ActiveOrderSet::activeIds.begin() == ActiveOrderSet::activeIds.end());
}

std::size_t ActiveOrderSet::size() const {
    return ActiveOrderSet::activeIds.size();
}

std::optional<OrderId> ActiveOrderSet::randomId(std::mt19937 &generator) const {
    if (ActiveOrderSet::empty()) { return std::nullopt; }

    std::uniform_int_distribution<std::size_t> distribution(0, ActiveOrderSet::size() - 1);
    std::size_t randomIndex = distribution(generator);

    return ActiveOrderSet::activeIds[randomIndex];

}