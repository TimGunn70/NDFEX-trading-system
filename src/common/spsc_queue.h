#pragma once

#include <atomic>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <type_traits>

// A bounded single-producer single-consumer ring buffer.
//
// "Single" is load-bearing and unchecked: exactly one thread may ever call
// push, exactly one other may ever call pop. Two producers corrupt it
// silently. In this system the producer is the OE reader thread and the
// consumer is the strategy thread (ARCHITECTURE 3.1).
//
// Full is fatal. A full queue means the consumer has stopped consuming, which
// in this design means the strategy thread is wedged or dead -- the producer
// cannot be outrunning it through normal trading, because the strategy is also
// the only thing that sends the orders the fills come from. Dropping a fill
// there would lose position-changing information while nobody is alive to read
// the drop counter, which is finding C4 rebuilt on purpose.
template <typename T, size_t Capacity>
class SpscQueue {
    static_assert(Capacity > 0, "Capacity must be non-zero");
    static_assert((Capacity & (Capacity - 1)) == 0,
                  "Capacity must be a power of two: the index wrap is a mask");
    static_assert(std::is_trivially_copyable<T>::value,
                  "T is published across threads by value");
    static_assert(std::is_default_constructible<T>::value,
                  "slots are default constructed up front");

public:
    static constexpr size_t capacity() { return Capacity; }

    SpscQueue() = default;
    SpscQueue(const SpscQueue&)            = delete;
    SpscQueue& operator=(const SpscQueue&) = delete;

    // Producer thread only. Aborts if the queue is full.
    void push(const T& item) {
        const size_t tail = tail_.load(std::memory_order_relaxed);
        const size_t head = head_.load(std::memory_order_acquire);

        if (tail - head == Capacity) {
            std::fprintf(stderr,
                         "FATAL: SpscQueue full (capacity=%zu, head=%zu, "
                         "tail=%zu). The consumer has stopped consuming.\n",
                         Capacity, head, tail);
            std::fflush(stderr);
            std::abort();
        }

        buf_[tail & (Capacity - 1)] = item;
        tail_.store(tail + 1, std::memory_order_release);
    }

    // Consumer thread only. Returns false and leaves `out` untouched if empty.
    bool pop(T& out) {
        const size_t head = head_.load(std::memory_order_relaxed);
        const size_t tail = tail_.load(std::memory_order_acquire);

        if (head == tail) return false;

        out = buf_[head & (Capacity - 1)];
        head_.store(head + 1, std::memory_order_release);
        return true;
    }

    // Consumer-side view. Both are approximate when called from the other
    // thread: the producer can push between the load and the caller acting on
    // the answer. Safe for logging and for the benchmark, never for deciding
    // whether a push will succeed.
    bool empty() const {
        return head_.load(std::memory_order_acquire) ==
               tail_.load(std::memory_order_acquire);
    }

    size_t size() const {
        const size_t tail = tail_.load(std::memory_order_acquire);
        const size_t head = head_.load(std::memory_order_acquire);
        return tail - head;
    }

private:
    // Indices count forward forever and are masked on use, so tail - head is
    // the occupancy and needs no "one slot reserved" trick to tell full from
    // empty. Unsigned wrap at 2^64 is defined and the subtraction stays
    // correct across it.
    //
    // alignas(64) puts the two indices on separate cache lines. Sharing one
    // would mean every producer store invalidates the consumer's copy and vice
    // versa -- false sharing, which costs far more than the 128 bytes.
    alignas(64) std::atomic<size_t> head_{0};  // written by the consumer only
    alignas(64) std::atomic<size_t> tail_{0};  // written by the producer only
    alignas(64) std::array<T, Capacity> buf_{};
};
