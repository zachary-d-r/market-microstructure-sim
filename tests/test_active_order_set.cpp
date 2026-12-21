// Unit tests for ActiveOrderSet.
//
// ActiveOrderSet keeps a set of order IDs with O(1) insert, remove, contains
// and uniform random selection (vector + ID->index map, swap-and-pop removal).
// Tested only through the public interface:
//   insert, remove, contains, empty, size, randomId(std::mt19937&).
//
// Random selection: tests never hard-code which ID a given seed returns
// (std::uniform_int_distribution is implementation-defined, so libc++ on
// macOS and libstdc++ on Linux differ). They check properties instead:
// membership, reproducibility with equal seeds, and uniformity.

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <map>
#include <optional>
#include <random>
#include <unordered_set>
#include <vector>

#include "active_order_set.hpp"
#include "types.hpp"

namespace {

// Check size(), empty() and contains() against the exact expected contents,
// plus a few IDs that must be absent.
void expectContents(const ActiveOrderSet& set, const std::vector<OrderId>& present,
                    const std::vector<OrderId>& absent = {}) {
    EXPECT_EQ(set.size(), present.size());
    EXPECT_EQ(set.empty(), present.empty());
    for (OrderId id : present) {
        EXPECT_TRUE(set.contains(id)) << "missing id " << id;
    }
    for (OrderId id : absent) {
        EXPECT_FALSE(set.contains(id)) << "unexpected id " << id;
    }
}

// randomId() reads the internal ID vector directly, so sampling is the only
// public way to see the vector's contents. Draw enough times that every
// member is almost surely seen, and require the set of draws to be exactly
// `present`: a stale or duplicated vector slot shows up here even when
// contains() (which reads the map) looks fine.
void expectSamplesExactly(const ActiveOrderSet& set, const std::vector<OrderId>& present) {
    std::mt19937 gen(424242);
    std::unordered_set<OrderId> seen;
    const std::unordered_set<OrderId> allowed(present.begin(), present.end());
    const int draws = 200 * static_cast<int>(present.size() + 1);
    for (int i = 0; i < draws; ++i) {
        const std::optional<OrderId> id = set.randomId(gen);
        if (present.empty()) {
            ASSERT_EQ(id, std::nullopt);
            return;
        }
        ASSERT_TRUE(id.has_value());
        ASSERT_EQ(allowed.count(id.value()), 1u) << "randomId returned " << id.value()
                                                 << ", which is not in the set";
        seen.insert(id.value());
    }
    EXPECT_EQ(seen.size(), allowed.size()) << "some members were never returned by randomId";
}

ActiveOrderSet makeSet(const std::vector<OrderId>& ids) {
    ActiveOrderSet set;
    for (OrderId id : ids) {
        EXPECT_TRUE(set.insert(id)) << "insert " << id;
    }
    return set;
}

}  // namespace

// ===========================================================================
// Insertion
// ===========================================================================

// A fresh set is empty.
TEST(ActiveOrderSetInsert, NewSetIsEmpty) {
    const ActiveOrderSet set;
    expectContents(set, {}, {0, 1, 42});
}

TEST(ActiveOrderSetInsert, InsertIntoEmptySet) {
    ActiveOrderSet set;
    EXPECT_TRUE(set.insert(7));
    expectContents(set, {7}, {0, 6, 8});
}

// Many distinct IDs, including boundary values 0 and max.
TEST(ActiveOrderSetInsert, InsertMultipleUniqueIds) {
    ActiveOrderSet set;
    const std::vector<OrderId> ids = {5, 0, 100, std::numeric_limits<OrderId>::max(), 3, 4};
    for (std::size_t i = 0; i < ids.size(); ++i) {
        EXPECT_TRUE(set.insert(ids[i])) << "id " << ids[i];
        EXPECT_EQ(set.size(), i + 1);
    }
    expectContents(set, ids, {1, 2, 6, 99, 101});
}

// Duplicates are rejected and do not change size or membership.
TEST(ActiveOrderSetInsert, RejectsDuplicateWithoutChangingSize) {
    ActiveOrderSet set = makeSet({1, 2, 3});
    EXPECT_FALSE(set.insert(2));
    EXPECT_FALSE(set.insert(1));
    EXPECT_FALSE(set.insert(3));
    EXPECT_FALSE(set.insert(3));
    expectContents(set, {1, 2, 3}, {0, 4});
}

// A duplicate insert must not leave a second copy behind: removing the ID
// once must remove it completely.
TEST(ActiveOrderSetInsert, RejectedDuplicateLeavesNoSecondCopy) {
    ActiveOrderSet set = makeSet({1, 2});
    ASSERT_FALSE(set.insert(1));
    EXPECT_TRUE(set.remove(1));
    expectContents(set, {2}, {1});
    EXPECT_FALSE(set.remove(1));
}

TEST(ActiveOrderSetInsert, MembershipAfterEachInsert) {
    ActiveOrderSet set;
    std::vector<OrderId> inserted;
    for (OrderId id : std::vector<OrderId>{10, 20, 30, 40}) {
        ASSERT_TRUE(set.insert(id));
        inserted.push_back(id);
        expectContents(set, inserted, {id + 1});
    }
}

TEST(ActiveOrderSetInsert, ReinsertPreviouslyRemovedId) {
    ActiveOrderSet set = makeSet({1, 2, 3});
    ASSERT_TRUE(set.remove(2));
    EXPECT_TRUE(set.insert(2));
    expectContents(set, {1, 2, 3});
    EXPECT_TRUE(set.remove(2));             // and it is fully removable again
    expectContents(set, {1, 3}, {2});
}

// ===========================================================================
// Removal
// ===========================================================================

TEST(ActiveOrderSetRemove, RemoveNonexistentId) {
    ActiveOrderSet set = makeSet({1, 2, 3});
    EXPECT_FALSE(set.remove(4));
    EXPECT_FALSE(set.remove(0));
    expectContents(set, {1, 2, 3}, {0, 4});
}

TEST(ActiveOrderSetRemove, RemoveFromEmptySet) {
    ActiveOrderSet set;
    EXPECT_FALSE(set.remove(1));
    EXPECT_FALSE(set.remove(0));
    expectContents(set, {}, {0, 1});
}

// First inserted element (index 0): the last element is moved into slot 0.
TEST(ActiveOrderSetRemove, RemoveFirstElement) {
    ActiveOrderSet set = makeSet({1, 2, 3, 4, 5});
    EXPECT_TRUE(set.remove(1));
    expectContents(set, {2, 3, 4, 5}, {1});
    expectSamplesExactly(set, {2, 3, 4, 5});
}

TEST(ActiveOrderSetRemove, RemoveMiddleElement) {
    ActiveOrderSet set = makeSet({1, 2, 3, 4, 5});
    EXPECT_TRUE(set.remove(3));
    expectContents(set, {1, 2, 4, 5}, {3});
    expectSamplesExactly(set, {1, 2, 4, 5});
}

// Last element: swap-and-pop swaps it with itself. Its own map entry must
// still be erased (not re-written by the "update moved element" step).
TEST(ActiveOrderSetRemove, RemoveLastElement) {
    ActiveOrderSet set = makeSet({1, 2, 3, 4, 5});
    EXPECT_TRUE(set.remove(5));
    expectContents(set, {1, 2, 3, 4}, {5});
    expectSamplesExactly(set, {1, 2, 3, 4});
    EXPECT_FALSE(set.remove(5));
}

TEST(ActiveOrderSetRemove, RemoveOnlyElement) {
    ActiveOrderSet set = makeSet({9});
    EXPECT_TRUE(set.remove(9));
    expectContents(set, {}, {9});
    EXPECT_TRUE(set.insert(9));             // usable again afterwards
    expectContents(set, {9});
}

TEST(ActiveOrderSetRemove, RemoveSameIdTwice) {
    ActiveOrderSet set = makeSet({1, 2, 3});
    EXPECT_TRUE(set.remove(2));
    EXPECT_FALSE(set.remove(2));
    expectContents(set, {1, 3}, {2});
}

// Removing 2 moves 5 (the last element) into 2's slot. Removing 5 next must
// use 5's UPDATED position; a stale index would remove the wrong ID or read
// past the end of the vector.
TEST(ActiveOrderSetRemove, RemoveElementMovedBySwapAndPop) {
    ActiveOrderSet set = makeSet({1, 2, 3, 4, 5});
    ASSERT_TRUE(set.remove(2));
    EXPECT_TRUE(set.remove(5));
    expectContents(set, {1, 3, 4}, {2, 5});
    expectSamplesExactly(set, {1, 3, 4});
    // A chain of moves: each removal of the front moves the current last.
    EXPECT_TRUE(set.remove(1));             // 4 moves to the front
    EXPECT_TRUE(set.remove(4));
    expectContents(set, {3}, {1, 2, 4, 5});
    expectSamplesExactly(set, {3});
}

// After a sequence of swap-and-pops, every remaining ID is still present
// and can be removed exactly once.
TEST(ActiveOrderSetRemove, AllRemainingIdsStillRemovable) {
    ActiveOrderSet set;
    for (OrderId id = 1; id <= 20; ++id) {
        ASSERT_TRUE(set.insert(id));
    }
    for (OrderId id : std::vector<OrderId>{1, 20, 10, 2, 19, 11}) {
        ASSERT_TRUE(set.remove(id)) << "id " << id;
    }
    std::vector<OrderId> remaining;
    for (OrderId id = 1; id <= 20; ++id) {
        if (set.contains(id)) {
            remaining.push_back(id);
        }
    }
    ASSERT_EQ(remaining.size(), 14u);
    expectSamplesExactly(set, remaining);
    for (OrderId id : remaining) {
        EXPECT_TRUE(set.remove(id)) << "id " << id;
        EXPECT_FALSE(set.contains(id)) << "id " << id;
        EXPECT_FALSE(set.remove(id)) << "id " << id;
    }
    expectContents(set, {});
}

// ===========================================================================
// State queries and rejected operations
// ===========================================================================

// size/empty/contains after insert, rejected insert, remove, rejected
// remove, removing the last element and reinserting.
TEST(ActiveOrderSetQueries, QueriesAfterEveryOperationType) {
    ActiveOrderSet set;
    expectContents(set, {}, {1});

    ASSERT_TRUE(set.insert(1));
    expectContents(set, {1});

    ASSERT_FALSE(set.insert(1));            // rejected insert
    expectContents(set, {1});

    ASSERT_TRUE(set.insert(2));
    expectContents(set, {1, 2});

    ASSERT_FALSE(set.remove(3));            // rejected remove
    expectContents(set, {1, 2}, {3});

    ASSERT_TRUE(set.remove(1));
    expectContents(set, {2}, {1});

    ASSERT_TRUE(set.remove(2));             // back to empty
    expectContents(set, {}, {1, 2});

    ASSERT_FALSE(set.remove(2));            // rejected on empty
    expectContents(set, {}, {2});

    ASSERT_TRUE(set.insert(2));             // reinsert
    expectContents(set, {2}, {1});
}

// Rejected operations change nothing, including what randomId() returns for
// a given seed.
TEST(ActiveOrderSetQueries, RejectedOperationsDoNotChangeSet) {
    ActiveOrderSet set = makeSet({4, 8, 15, 16, 23, 42});
    std::vector<OrderId> before;
    std::mt19937 genBefore(123);
    for (int i = 0; i < 200; ++i) {
        before.push_back(set.randomId(genBefore).value());
    }

    EXPECT_FALSE(set.insert(4));
    EXPECT_FALSE(set.insert(42));
    EXPECT_FALSE(set.remove(5));
    EXPECT_FALSE(set.remove(0));
    expectContents(set, {4, 8, 15, 16, 23, 42}, {0, 5});

    std::mt19937 genAfter(123);
    for (int i = 0; i < 200; ++i) {
        EXPECT_EQ(set.randomId(genAfter).value(), before[static_cast<std::size_t>(i)]) << "draw " << i;
    }
}

// ===========================================================================
// Random selection
// ===========================================================================

TEST(ActiveOrderSetRandom, EmptySetReturnsNullopt) {
    const ActiveOrderSet set;
    std::mt19937 gen(1);
    EXPECT_EQ(set.randomId(gen), std::nullopt);
}

// Becomes nullopt again after everything is removed.
TEST(ActiveOrderSetRandom, EmptiedSetReturnsNullopt) {
    ActiveOrderSet set = makeSet({1, 2});
    ASSERT_TRUE(set.remove(1));
    ASSERT_TRUE(set.remove(2));
    std::mt19937 gen(1);
    EXPECT_EQ(set.randomId(gen), std::nullopt);
}

TEST(ActiveOrderSetRandom, SingleIdAlwaysReturned) {
    const ActiveOrderSet set = makeSet({77});
    std::mt19937 gen(2026);
    for (int i = 0; i < 1000; ++i) {
        EXPECT_EQ(set.randomId(gen), std::optional<OrderId>{77}) << "draw " << i;
    }
}

TEST(ActiveOrderSetRandom, NeverReturnsRemovedId) {
    ActiveOrderSet set = makeSet({1, 2, 3, 4, 5, 6});
    ASSERT_TRUE(set.remove(2));
    ASSERT_TRUE(set.remove(6));             // last element
    ASSERT_TRUE(set.remove(1));             // first element
    std::mt19937 gen(99);
    for (int i = 0; i < 10'000; ++i) {
        const std::optional<OrderId> id = set.randomId(gen);
        ASSERT_TRUE(id.has_value());
        EXPECT_TRUE(id.value() == 3 || id.value() == 4 || id.value() == 5)
            << "draw " << i << " returned " << id.value();
    }
}

// Every draw is a member, and every member is drawn eventually.
TEST(ActiveOrderSetRandom, OnlyReturnsInsertedIds) {
    const std::vector<OrderId> ids = {1000, 2000, 3000, 4000, 5000, 6000, 7000};
    const ActiveOrderSet set = makeSet(ids);
    const std::unordered_set<OrderId> allowed(ids.begin(), ids.end());
    std::unordered_set<OrderId> seen;
    std::mt19937 gen(5);
    for (int i = 0; i < 10'000; ++i) {
        const OrderId id = set.randomId(gen).value();
        ASSERT_EQ(allowed.count(id), 1u) << "draw " << i << " returned " << id;
        seen.insert(id);
    }
    EXPECT_EQ(seen.size(), ids.size()) << "some IDs were never selected";
}

// Two sets built the same way + two generators with the same seed give the
// same sequence of selections.
TEST(ActiveOrderSetRandom, ReproducibleWithEqualSeeds) {
    const std::vector<OrderId> ids = {3, 1, 4, 15, 9, 26, 5, 35};
    ActiveOrderSet a = makeSet(ids);
    ActiveOrderSet b = makeSet(ids);
    ASSERT_TRUE(a.remove(4));
    ASSERT_TRUE(b.remove(4));
    for (std::uint32_t seed : std::vector<std::uint32_t>{0, 1, 42, 123456789}) {
        SCOPED_TRACE(::testing::Message() << "seed " << seed);
        std::mt19937 genA(seed);
        std::mt19937 genB(seed);
        for (int i = 0; i < 1000; ++i) {
            ASSERT_EQ(a.randomId(genA), b.randomId(genB)) << "draw " << i;
        }
    }
}

// randomId() is const and must not change membership or size, even after
// many draws.
TEST(ActiveOrderSetRandom, SamplingDoesNotModifySet) {
    ActiveOrderSet set = makeSet({10, 20, 30, 40});
    std::mt19937 gen(7);
    for (int i = 0; i < 50'000; ++i) {
        set.randomId(gen);
    }
    expectContents(set, {10, 20, 30, 40}, {0, 50});
    for (OrderId id : std::vector<OrderId>{10, 20, 30, 40}) {
        EXPECT_TRUE(set.remove(id));
    }
    expectContents(set, {});
}

// 100,000 draws from 5 IDs: each should get about 20,000.
// - Per-ID: standard deviation is sqrt(100000 * 0.2 * 0.8) ~= 126.5, so a
//   +-1,000 band (about 8 sigma) only fails for a real bias.
// - Overall: chi-square with 4 degrees of freedom; 18.47 is the p = 0.001
//   critical value. The seed is fixed, so the result is deterministic.
TEST(ActiveOrderSetRandom, SelectionIsApproximatelyUniform) {
    // Built with removals so the vector order differs from insertion order.
    ActiveOrderSet set = makeSet({1, 2, 3, 4, 5, 6, 7});
    ASSERT_TRUE(set.remove(1));
    ASSERT_TRUE(set.remove(6));
    std::map<OrderId, int> counts;
    std::mt19937 gen(20261220);
    const int draws = 100'000;
    for (int i = 0; i < draws; ++i) {
        ++counts[set.randomId(gen).value()];
    }
    ASSERT_EQ(counts.size(), 5u);
    const double expected = draws / 5.0;
    double chiSquare = 0.0;
    for (const std::pair<const OrderId, int>& entry : counts) {
        SCOPED_TRACE(::testing::Message() << "id " << entry.first << " count " << entry.second);
        EXPECT_NEAR(entry.second, expected, 1000.0);
        const double diff = entry.second - expected;
        chiSquare += diff * diff / expected;
    }
    EXPECT_LT(chiSquare, 18.47) << "chi-square " << chiSquare;
}

// ===========================================================================
// Stress
// ===========================================================================

// Thousands of sequential inserts force many vector reallocations and hash
// map rehashes; then remove every other ID, then the rest in reverse.
TEST(ActiveOrderSetStress, BulkInsertAndRemove) {
    ActiveOrderSet set;
    const OrderId n = 50'000;
    for (OrderId id = 0; id < n; ++id) {
        ASSERT_TRUE(set.insert(id)) << "id " << id;
    }
    ASSERT_EQ(set.size(), static_cast<std::size_t>(n));
    for (OrderId id = 0; id < n; id += 2) {
        ASSERT_TRUE(set.remove(id)) << "id " << id;
    }
    ASSERT_EQ(set.size(), static_cast<std::size_t>(n / 2));
    for (OrderId id = 0; id < n; ++id) {
        ASSERT_EQ(set.contains(id), id % 2 == 1) << "id " << id;
    }
    for (OrderId k = 0; k < n / 2; ++k) {      // odd IDs, highest first
        const OrderId id = n - 1 - 2 * k;
        ASSERT_TRUE(set.remove(id)) << "id " << id;
    }
    expectContents(set, {}, {0, 1, n - 1});
}

// Grow, shrink to empty, and grow again several times with scattered IDs.
TEST(ActiveOrderSetStress, RepeatedGrowAndShrink) {
    ActiveOrderSet set;
    std::mt19937_64 rng(31337);
    for (int round = 0; round < 5; ++round) {
        SCOPED_TRACE(::testing::Message() << "round " << round);
        std::vector<OrderId> ids;
        std::unordered_set<OrderId> unique;
        std::uniform_int_distribution<OrderId> idDist(0, std::numeric_limits<OrderId>::max());
        while (ids.size() < 5000) {
            const OrderId id = idDist(rng);
            if (unique.insert(id).second) {
                ids.push_back(id);
            }
        }
        for (OrderId id : ids) {
            ASSERT_TRUE(set.insert(id));
        }
        ASSERT_EQ(set.size(), ids.size());
        std::shuffle(ids.begin(), ids.end(), rng);
        for (OrderId id : ids) {
            ASSERT_TRUE(set.remove(id));
        }
        ASSERT_TRUE(set.empty());
    }
}

// Randomised insert/remove/sample sequence checked against std::unordered_set
// after every operation (size, return values, sampled ID) and with a full
// membership sweep every 1,000 operations.
TEST(ActiveOrderSetStress, RandomOperationsMatchReferenceSet) {
    for (std::uint64_t seed : std::vector<std::uint64_t>{1, 42, 987654321}) {
        SCOPED_TRACE(::testing::Message() << "seed " << seed);
        ActiveOrderSet set;
        std::unordered_set<OrderId> reference;
        std::mt19937_64 rng(seed);
        std::mt19937 sampler(static_cast<std::uint32_t>(seed));
        std::uniform_int_distribution<OrderId> idDist(0, 4999);
        std::uniform_int_distribution<int> opDist(0, 99);

        for (int step = 0; step < 100'000; ++step) {
            const int op = opDist(rng);
            const OrderId id = idDist(rng);
            if (op < 50) {
                const bool expected = reference.insert(id).second;
                ASSERT_EQ(set.insert(id), expected) << "insert " << id << " at step " << step;
            } else if (op < 90) {
                const bool expected = reference.erase(id) == 1;
                ASSERT_EQ(set.remove(id), expected) << "remove " << id << " at step " << step;
            } else {
                const std::optional<OrderId> sample = set.randomId(sampler);
                if (reference.empty()) {
                    ASSERT_EQ(sample, std::nullopt) << "step " << step;
                } else {
                    ASSERT_TRUE(sample.has_value()) << "step " << step;
                    ASSERT_EQ(reference.count(sample.value()), 1u)
                        << "sampled " << sample.value() << " not in set at step " << step;
                }
            }
            ASSERT_EQ(set.size(), reference.size()) << "step " << step;
            ASSERT_EQ(set.empty(), reference.empty()) << "step " << step;
            ASSERT_EQ(set.contains(id), reference.count(id) == 1) << "id " << id << " step " << step;

            if (step % 1000 == 999) {
                for (OrderId probe = 0; probe < 5000; ++probe) {
                    ASSERT_EQ(set.contains(probe), reference.count(probe) == 1)
                        << "probe " << probe << " at step " << step;
                }
            }
            if (step % 20000 == 19999) {
                SCOPED_TRACE(::testing::Message() << "sample sweep at step " << step);
                expectSamplesExactly(set, std::vector<OrderId>(reference.begin(), reference.end()));
            }
        }

        // Finally every remaining ID must be removable exactly once.
        for (OrderId id : std::vector<OrderId>(reference.begin(), reference.end())) {
            ASSERT_TRUE(set.remove(id)) << "id " << id;
        }
        ASSERT_TRUE(set.empty());
    }
}
