// C4/M1 — the SPSC queue under two real threads.
//
// This is the test that justifies the atomics. Everything in
// test_spsc_queue.cpp passes with plain size_t indices and no memory ordering
// whatsoever; nothing single-threaded can tell you the release/acquire pairs
// are needed. Here, one thread pushes while another pops, which is the only
// arrangement in which getting the ordering wrong can be observed.
//
// Two independent detectors:
//
//   1. The payload carries a value and its bitwise complement. A slot that is
//      read while half-written fails the complement check, which is what a
//      missing release/acquire pair on tail_ would eventually produce.
//   2. Under ENABLE_TSAN, ThreadSanitizer reports the race directly, whether
//      or not it happens to corrupt a value on this run. That matters because
//      detector 1 is probabilistic and this machine is one particular CPU.
//
// Run it both ways. A pass here under ASan alone proves much less than it
// looks like it does.

#include <atomic>
#include <cstdint>
#include <thread>

#include "spsc_queue.h"
#include "test_main.h"

namespace {

// seq and its complement travel in the same slot, so a torn read is visible
// without needing to know what the "right" value was.
struct Payload {
    uint64_t seq;
    uint64_t inv;
};

constexpr size_t kCapacity = 64;       // small on purpose: forces constant wrap
constexpr uint64_t kItems  = 200000;

}  // namespace

TEST(spsc_queue_threaded_transfers_every_item_in_order) {
    SpscQueue<Payload, kCapacity> q;

    std::atomic<uint64_t> torn{0};
    std::atomic<uint64_t> out_of_order{0};

    std::thread producer([&q] {
        for (uint64_t i = 0; i < kItems; ++i) {
            // Fatal-on-full means the producer must never outrun the consumer,
            // so wait for room rather than pushing into a full queue.
            //
            // Reading size() from the producer is sound here even though it is
            // documented as approximate: this thread owns tail_, and head_ only
            // ever grows, so an observed size below Capacity can only become
            // more stale in the direction of more free space. The reverse check
            // (a consumer deciding a pop will succeed) is NOT safe this way.
            while (q.size() == kCapacity) {
                std::this_thread::yield();
            }
            q.push(Payload{i, ~i});
        }
    });

    uint64_t received = 0;
    while (received < kItems) {
        Payload p{};
        if (!q.pop(p)) {
            std::this_thread::yield();
            continue;
        }
        if (p.inv != ~p.seq)      torn.fetch_add(1, std::memory_order_relaxed);
        if (p.seq != received)    out_of_order.fetch_add(1, std::memory_order_relaxed);
        ++received;
    }

    producer.join();

    EXPECT_EQ(received, kItems);
    EXPECT_EQ(torn.load(), 0u);
    EXPECT_EQ(out_of_order.load(), 0u);
    EXPECT_TRUE(q.empty());
}

// The consumer starting first, and repeatedly finding the queue empty, is the
// ordinary steady state for a fill queue: the strategy drains far faster than
// the exchange fills. It also exercises pop()'s empty path under contention,
// where a stale read of tail_ would show up as a lost item.
TEST(spsc_queue_threaded_survives_a_starved_consumer) {
    SpscQueue<Payload, kCapacity> q;
    constexpr uint64_t kFew = 5000;

    std::atomic<bool> go{false};

    std::thread producer([&q, &go] {
        while (!go.load(std::memory_order_acquire)) {
            std::this_thread::yield();
        }
        for (uint64_t i = 0; i < kFew; ++i) {
            while (q.size() == kCapacity) std::this_thread::yield();
            q.push(Payload{i, ~i});
        }
    });

    uint64_t received = 0;
    uint64_t empty_polls = 0;
    go.store(true, std::memory_order_release);

    while (received < kFew) {
        Payload p{};
        if (!q.pop(p)) {
            ++empty_polls;
            continue;
        }
        EXPECT_TRUE(p.inv == ~p.seq);
        EXPECT_TRUE(p.seq == received);
        ++received;
    }

    producer.join();
    EXPECT_EQ(received, kFew);
    EXPECT_TRUE(q.empty());
    (void)empty_polls;  // not asserted: scheduling decides how many there are
}
