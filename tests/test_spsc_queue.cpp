// C4/M1 — the single-producer single-consumer queue carrying fills from the
// OE reader thread to the strategy thread.
//
// IMPORTANT: everything here is single-threaded. These tests pin down the ring
// arithmetic — wrap-around, capacity, FIFO order, the fatal-on-full policy —
// and nothing else. A version of this queue with plain size_t indices and no
// memory ordering at all would pass every one of them. The atomics are
// justified by the TSan stress test, not by this file.

#include <sys/wait.h>
#include <unistd.h>

#include <csignal>
#include <cstdint>
#include <cstdio>
#include <type_traits>

#include "spsc_queue.h"
#include "test_main.h"

TEST(spsc_queue_starts_empty) {
    SpscQueue<int, 4> q;
    EXPECT_TRUE(q.empty());
    EXPECT_EQ(q.size(), 0u);

    int out = -1;
    EXPECT_FALSE(q.pop(out));
    EXPECT_EQ(out, -1);  // a failed pop must not touch the caller's value
}

TEST(spsc_queue_round_trips_one_item) {
    SpscQueue<int, 4> q;
    q.push(42);

    EXPECT_FALSE(q.empty());
    EXPECT_EQ(q.size(), 1u);

    int out = 0;
    EXPECT_TRUE(q.pop(out));
    EXPECT_EQ(out, 42);
    EXPECT_TRUE(q.empty());
}

TEST(spsc_queue_is_fifo) {
    SpscQueue<int, 4> q;
    q.push(1);
    q.push(2);
    q.push(3);

    int a = 0, b = 0, c = 0;
    EXPECT_TRUE(q.pop(a));
    EXPECT_TRUE(q.pop(b));
    EXPECT_TRUE(q.pop(c));
    EXPECT_EQ(a, 1);
    EXPECT_EQ(b, 2);
    EXPECT_EQ(c, 3);
}

// Capacity really is Capacity. A ring that reserves a slot to tell full from
// empty would only hold 3 here, and this is where that shows up.
TEST(spsc_queue_holds_exactly_capacity) {
    SpscQueue<int, 4> q;
    for (int i = 0; i < 4; ++i) q.push(i);

    EXPECT_EQ(q.size(), 4u);

    for (int i = 0; i < 4; ++i) {
        int out = -1;
        EXPECT_TRUE(q.pop(out));
        EXPECT_EQ(out, i);
    }
    EXPECT_TRUE(q.empty());
}

// The indices run forward forever and are masked on use. Cycling well past
// Capacity catches a mask applied to the wrong value, or an index reset.
TEST(spsc_queue_wraps_around) {
    SpscQueue<int, 4> q;

    for (int round = 0; round < 100; ++round) {
        q.push(round * 2);
        q.push(round * 2 + 1);

        int a = 0, b = 0;
        EXPECT_TRUE(q.pop(a));
        EXPECT_TRUE(q.pop(b));
        if (a != round * 2 || b != round * 2 + 1) {
            EXPECT_EQ(a, round * 2);
            EXPECT_EQ(b, round * 2 + 1);
            return;  // one report is enough; do not print 100 of them
        }
    }
    EXPECT_TRUE(q.empty());
}

// The producer stays permanently ahead of the consumer without the queue ever
// emptying, which is how it behaves in practice. Occupancy is held at a steady
// 2 so the read and write indices chase each other around the ring at
// different offsets — pushing and popping in lockstep from empty would only
// ever exercise slot 0.
//
// Note this test must keep occupancy below Capacity by construction. An
// earlier version pushed 3 and popped 1 per round, which is a net +2 and
// genuinely overflows a capacity of 8 by the fourth round: the queue aborted,
// correctly, and the test was the thing that was wrong.
TEST(spsc_queue_survives_partial_drains) {
    SpscQueue<int, 8> q;
    int next_push = 0;
    int next_pop  = 0;

    q.push(next_push++);
    q.push(next_push++);

    for (int round = 0; round < 50; ++round) {
        for (int i = 0; i < 3; ++i) q.push(next_push++);

        for (int i = 0; i < 3; ++i) {
            int out = -1;
            EXPECT_TRUE(q.pop(out));
            if (out != next_pop) {
                EXPECT_EQ(out, next_pop);
                return;
            }
            ++next_pop;
        }
        EXPECT_EQ(q.size(), 2u);
    }

    EXPECT_EQ(q.size(), static_cast<size_t>(next_push - next_pop));
}

// The fatal-on-full policy, exercised for real in a forked child.
//
// A full queue means the strategy thread has stopped consuming, which it can
// only do by being wedged or dead. There is nothing useful to do with the
// fill, so the queue aborts rather than dropping position-changing events on
// the floor. assert() would have been wrong here: it compiles out under
// NDEBUG, so the policy would vanish in exactly the build that trades.
TEST(spsc_queue_overflow_aborts) {
    // stdout is fully buffered when it is not a terminal, and fork() copies
    // the unflushed buffer into the child. Without this the child's abort
    // flushes its inherited copy and every PASS line printed so far appears
    // twice. Flush before forking so the child starts with an empty buffer.
    std::fflush(stdout);

    const pid_t pid = fork();
    if (pid == 0) {
        SpscQueue<int, 4> q;
        for (int i = 0; i < 4; ++i) q.push(i);
        q.push(99);   // one past capacity
        _exit(0);     // must not be reached
    }

    EXPECT_TRUE(pid > 0);
    int status = 0;
    EXPECT_TRUE(waitpid(pid, &status, 0) == pid);
    EXPECT_TRUE(WIFSIGNALED(status));
    if (WIFSIGNALED(status)) {
        EXPECT_EQ(WTERMSIG(status), SIGABRT);
    }
}

TEST(spsc_queue_rejects_non_power_of_two_at_compile_time) {
    // Not something a runtime test can check: a bad Capacity must fail to
    // compile. Recorded here so the intent is written down next to the tests
    // that can run. See the static_asserts in spsc_queue.h.
    EXPECT_TRUE((SpscQueue<int, 1>::capacity() == 1));
    EXPECT_TRUE((SpscQueue<int, 1024>::capacity() == 1024));
}
