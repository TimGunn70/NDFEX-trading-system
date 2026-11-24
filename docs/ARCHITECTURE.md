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

<!-- Prompt: pick the two or three findings that are consequences of the
     *structure*, not of a typo. C4 is the obvious one. Explain the causal
     chain: no reader thread -> fills queue in the socket buffer -> the
     "sell until flat" loop polls a position that cannot change -> oversell.

     This section is the one you will actually be asked about. -->

## 3. Target design

<!-- Prompt: three threads — MD listener, strategy, OE reader. For each one,
     state: what it owns exclusively, what it reads, and what it is forbidden
     from touching. If two threads can write the same bytes, say why that is
     safe or change the design. -->

### 3.1 Thread ownership table

| Thread | Owns (sole writer) | Reads | Never touches |
|---|---|---|---|
| MD listener | | | |
| Strategy | | | |
| OE reader | | | |

<!-- Prompt: fill this in before writing any threading code. If a cell is hard
     to fill, the design is not finished. -->

### 3.2 Queues between threads

<!-- Prompt: for each edge in the diagram — what type, what capacity, and what
     happens when it is full. "It won't fill up" is not an answer; say what the
     code does when it does.

     Be able to defend: why SPSC rather than a mutex + condition_variable? What
     is the actual measured or argued cost you are avoiding? An interviewer who
     hears "lock-free is faster" and nothing else will push, so have the real
     reason ready — or admit a mutex would be fine here and say why you still
     chose otherwise. -->

### 3.3 Top-of-book publication

<!-- Prompt: M2 says five independent atomics can be read in inconsistent
     combinations. Describe the replacement.

     If you choose a seqlock: write the exact store/load ordering and say which
     memory_order each operation needs and why. If you choose a single atomic
     snapshot struct: say whether it is lock-free on arm64 at that size, and how
     you checked rather than assumed. -->

## 4. Order lifecycle

<!-- Prompt: the state machine. States, the events that move between them, and
     the transitions that must be rejected.

     The bug this replaces: ACK was treated as a fill (C2), so a resting order
     counted as hedged. State the invariant that makes that impossible to write
     again, not just the corrected code. -->

```
<!-- states and transitions -->
```

## 5. Failure handling

<!-- Prompt: one line each for what the system does when —
       - a market-data sequence number gaps (P1)
       - the OE socket dies mid-write (P3)
       - a request gets no response at all (C5)
       - SIGINT arrives with live orders resting (P4)
       - local position disagrees with the exchange (P5) -->

## 6. What I would do differently with more time

<!-- Prompt: name the shortcuts honestly. This section is worth more in an
     interview than the rest of the document, because it is the one they cannot
     predict. Include at least one thing you got wrong and had to back out. -->
