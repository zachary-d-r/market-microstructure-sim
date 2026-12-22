#include "optimized_order_book.hpp"

// The one explicit instantiation of the pooled order book. The definitions are in basic_order_book.hpp.
template class BasicOrderBook<PooledStorage>;
