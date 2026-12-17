// Single-threaded deterministic replay + latency benchmark.

#include "order_book.hpp"
#include "types.hpp"
#include <iostream>

int main(int /*argc*/, char* /*argv*/[]) {
    // TODO: load events, replay them through the book, report latency.

    Order order1;

    order1.id = 0;
    order1.price = 100;
    order1.quantity = 50;
    order1.side = Side::Buy;

    std::cout << order1.id << std::endl << order1.price << std::endl << sizeof(Order) << std::endl;

    return 0;
}
