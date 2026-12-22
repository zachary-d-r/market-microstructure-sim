#include "order_book.hpp"

// The one explicit instantiation of the standard order book. The definitions are in basic_order_book.hpp; this just compiles them once for the library.
template class BasicOrderBook<StandardStorage>;
