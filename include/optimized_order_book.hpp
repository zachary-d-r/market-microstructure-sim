#pragma once

// OptimizedOrderBook: the same BasicOrderBook (identical validation, matching
// and modification logic) backed by PooledStorage, a fixed-capacity OrderPool
// with intrusive PriceLevel queues.
//
// Capacity is chosen at construction and never grows:
//   OptimizedOrderBook book(std::in_place, 100'000);   // up to 100k resting orders
//
// Behaviour differs from OrderBook only when the pool is full. See
// docs/pooled_storage.md.

#include "basic_order_book.hpp"
#include "pooled_storage.hpp"
#include "types.hpp"

using OptimizedOrderBook = BasicOrderBook<PooledStorage>;

// Instantiated once in optimized_order_book.cpp; other files reuse it.
extern template class BasicOrderBook<PooledStorage>;
