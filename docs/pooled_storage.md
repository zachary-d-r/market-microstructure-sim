# PooledStorage vs StandardStorage

`OrderBook` is `BasicOrderBook<StandardStorage>`. `OptimizedOrderBook` is
`BasicOrderBook<PooledStorage>`. Both use the same validation, matching and
modification code, so the only differences come from the pool having a fixed
capacity.

```cpp
OptimizedOrderBook book(std::in_place, 100'000);   // at most 100k resting orders
```

From the command line:

```sh
./build/debug/replay events.csv                    # OrderBook
./build/debug/replay events.csv --pooled 100000    # OptimizedOrderBook
```

## When the two books behave the same

If the pool never fills up when a limit order arrives, the two books are
indistinguishable. They produce the same acceptances and the same trades, in
the same order. Best bid and ask, spread, midprice, order and level counts,
and `containsOrder` also match after every event. For a given stream, the
smallest capacity that guarantees this is **(the largest number of orders
`OrderBook` ever has resting) + 1**. The tests check this.

## When the pool is full (`orderCount() == capacity`)

| Situation | OrderBook | OptimizedOrderBook |
|---|---|---|
| New limit order (`submitOrder`) | Matches, and any remainder rests | **Rejected before matching**: `orderAccepted = false`, no trades, book unchanged. This happens even if the order would have filled completely without resting. |
| `addRestingOrder` | Rests | Returns `false` |
| Market order | Executes | Executes the same way. Market orders never use a slot. |
| `modifyOrder` | Works | Works the same way. It cancels the old order before resubmitting, so a slot is always free. |
| `cancelOrder` | Works | Works the same way, and frees a slot. |

Why limit orders are rejected up front: whether a limit order will need to
rest is only known after matching. Checking capacity first guarantees that a
rejected order never has trades. If the check came after matching, an order
could trade and then be reported as rejected. Matching only frees slots, so
if a slot is free before matching, the remainder is guaranteed to fit.

Knock-on effect: after a limit order is rejected, later cancels and modifies
of that order id are also rejected. The pooled book never stored the order,
while the standard book did.

A capacity of 0 is legal. It accepts only market orders, which never find
liquidity because nothing can rest.
