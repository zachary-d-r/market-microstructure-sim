#include "types.hpp"
#include "replay_engine.hpp"

// processEvent and replay are templates; see replay_engine.hpp.

bool ReplayEngine::validateStream(const std::vector<Event> &events) const {
    for (std::size_t i = 1; i < events.size(); i++) {
        if (events[i].sequenceNumber <= events[i-1].sequenceNumber) { return false; }
    }

    return true;
}
