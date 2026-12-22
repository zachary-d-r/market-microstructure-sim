#pragma once

#include "basic_order_book.hpp"
#include "standard_storage.hpp"
#include "types.hpp"

using OrderBook = BasicOrderBook<StandardStorage>;

// Instantiated once in order_book.cpp; other files reuse that instantiation.
extern template class BasicOrderBook<StandardStorage>;
