# Architecture

## 1. What the system does

Market data arrives via UDP multicast and orders are sent to the exchange through TCP.
There are two planned strategies: market making on BLUE and GOLD, and create/redeem
arbitrage on the UNDY ETF and its underlyings. When the basket of underlyings costs less than UNDY,
the arb buys the underlyings, sells UNDY, and calls create to swap one for the other, ending flat.
When UNDY costs less than the basket, it buys UNDY, calls redeem, and sells the underlyings.

## 2. Current design (as inherited)

The inherited bot runs three threads: `main`, `md_thread`, and `pnl_thread`. After setup, `main`
sits idle in `join()`. Market data enters on md_thread, which updates the order books. Orders
leave through `OEClient::send_raw()` over TCP. A fill only becomes a position change when
some thread is blocked inside `wait_for_response()`. Since `ETFArb` currently does not run,
fills are not processed.

### 2.1 Why it fails

Finding C4 presents a major issue: fills are only read while blocked. There is no thread dedicated
to reading the TCP socket, so a FILL is only processed when some thread happens to be inside
`wait_for_response()`. The arb's exit loop sends a SELL, which returns on the ACK, then sleeps and
reads the position. During the sleep the fill sits unread in the kernel's receive buffer, so the
position is stale. The loop sells again, and with 10 UNDY it can sell up to 50, leaving the bot
short 40 with no hedge.

Another major shortcoming of the current architecture is described by MM3. In the competition version,
there is only one fill callback for the two separate strategies. OEClient stores a single fill
handler, so whichever strategy registers last receives every fill, and the other's records go
stale. The team worked around this by relying on construction order and merging both strategies
into a single run_with_mm loop, coupling them by accident rather than by design.

Furthermore, finding MM2 explains another structural failure of the bot: blocking cancel then replace.
Each requote involves four blocking, sequential round trips on the strategy thread: cancel bid, cancel ask,
place bid, place ask. During that sequence the MM is briefly one-sided or fully absent from the book.
In addition, the requote is triggered by a mid move, so the quote still resting is priced off the old mid.
After an up move, the old ask sits below the fair value and gets picked off by better informed traders.

## 3. Target design

The target design runs three threads: MD listener, strategy, and OE reader. A dedicated OE reader thread does nothing but read the TCP socket, so fills are processed as soon as they arrive rather than only while a caller is blocked (C4). Every piece of mutable state has exactly one writing thread, and threads communicate through a queue or a published snapshot, so no two threads write the same data (M1).

### 3.1 Thread ownership table

| Thread | Owns (sole writer) | Reads | Never touches |
|---|---|---|---|
| MD listener | UDP sockets, order books, top of book snapshot | - | positions, PnL, order records, TCP socket, both ends of the fill queue |
| Strategy | positions, PnL, order records, TCP socket (write side), fill queue (pop end) | top of book snapshot | order books, UDP sockets, TCP socket (read side) |
| OE reader | TCP socket (read side), fill queue (push end) | - | positions, PnL, order records, order books, UDP sockets, TCP socket (write side) |


### 3.2 Queues between threads

Open: to be written with the threading rework.

### 3.3 Top-of-book publication

Open: to be written with the threading rework.

## 4. Order lifecycle

Open: to be written with the order state machine (C2, C3, C5–C7).

## 5. Failure handling

Open: to be written with the robustness work (P1, P3–P5)

## 6. What I would do differently with more time

Open
