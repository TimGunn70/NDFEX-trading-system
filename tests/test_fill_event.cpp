// M1/C4 — the fill event that crosses the SPSC queue from the OE reader
// thread to the strategy thread.
//
// The point of these tests is what the event does NOT do. It does not resolve
// symbol or side (the strategy owns order records — ARCHITECTURE 3.1), it does
// not interpret the flags byte, and it does not read a clock. Each of those
// would put a decision in the wrong thread.

#include <cstring>
#include <type_traits>

#include "fill_event.h"
#include "oe_messages.h"
#include "test_main.h"

namespace {

// A wire fill with only the fields make_fill_event() is allowed to read set.
// The header is zeroed: if the conversion ever starts depending on it, these
// tests should be the thing that notices.
ndfex::oe::order_fill wire_fill(uint64_t order_id, uint32_t qty, int32_t price,
                                uint8_t flags) {
    ndfex::oe::order_fill msg;
    std::memset(&msg, 0, sizeof(msg));
    msg.order_id = order_id;
    msg.quantity = qty;
    msg.price    = price;
    msg.flags    = flags;
    return msg;
}

}  // namespace

TEST(fill_event_copies_wire_fields) {
    const ndfex::oe::order_fill msg = wire_fill(0xDEADBEEFCAFEULL, 7, 1234, 0);
    const FillEvent ev = make_fill_event(msg, 0);

    EXPECT_EQ(ev.order_id, 0xDEADBEEFCAFEULL);
    EXPECT_EQ(ev.qty, 7u);
    EXPECT_EQ(ev.price, 1234);
}

// price is int32_t on the wire and must stay signed all the way through.
// Truncating it to unsigned anywhere books a fill at roughly +4.29 billion.
TEST(fill_event_keeps_price_signed) {
    const ndfex::oe::order_fill msg = wire_fill(1, 1, -250, 0);
    const FillEvent ev = make_fill_event(msg, 0);

    EXPECT_EQ(ev.price, -250);
    EXPECT_TRUE(ev.price < 0);
}

// THE REGRESSION GUARD. The previous FillEvent carried `bool closed`, computed
// as `flags == CLOSED`. That collapsed NONE and PARTIAL_FILL into the same
// value and silently reported any unrecognised byte as "not closed" — failing
// open on exactly the case you most want to notice. The raw byte survives now;
// deciding what it means is the strategy thread's job, not this function's.
TEST(fill_event_preserves_raw_flags) {
    const uint8_t none    = static_cast<uint8_t>(ndfex::oe::FILL_FLAGS::NONE);
    const uint8_t partial = static_cast<uint8_t>(ndfex::oe::FILL_FLAGS::PARTIAL_FILL);
    const uint8_t closed  = static_cast<uint8_t>(ndfex::oe::FILL_FLAGS::CLOSED);
    const uint8_t unknown = 0x7F;  // not a value this protocol version defines

    EXPECT_EQ(make_fill_event(wire_fill(1, 1, 100, none), 0).flags, none);
    EXPECT_EQ(make_fill_event(wire_fill(1, 1, 100, partial), 0).flags, partial);
    EXPECT_EQ(make_fill_event(wire_fill(1, 1, 100, closed), 0).flags, closed);
    EXPECT_EQ(make_fill_event(wire_fill(1, 1, 100, unknown), 0).flags, unknown);

    // The three defined values must remain mutually distinguishable after the
    // conversion. Under the old bool this assertion was unwritable.
    EXPECT_NE(make_fill_event(wire_fill(1, 1, 100, partial), 0).flags,
              make_fill_event(wire_fill(1, 1, 100, none), 0).flags);
}

// recv_ns is stamped by the OE reader the instant the frame comes off the
// socket and is then carried, untouched. The conversion must not call a clock
// of its own: if it did, the timestamp would measure when the strategy got
// around to looking, which is the opposite of what it is for.
TEST(fill_event_carries_caller_timestamp) {
    const ndfex::oe::order_fill msg = wire_fill(1, 1, 100, 0);

    EXPECT_EQ(make_fill_event(msg, 0).recv_ns, 0u);
    EXPECT_EQ(make_fill_event(msg, 1234567890123ULL).recv_ns, 1234567890123ULL);

    // Same input, same output. A clock inside the conversion breaks this.
    EXPECT_EQ(make_fill_event(msg, 42).recv_ns, make_fill_event(msg, 42).recv_ns);
}

// The SPSC queue stores elements by value in a fixed array and publishes them
// with a release store. That is only sound for a type that can be copied with
// memcpy semantics — no heap, no ownership, no user-defined copy.
TEST(fill_event_is_trivially_copyable) {
    static_assert(std::is_trivially_copyable<FillEvent>::value,
                  "FillEvent crosses a thread boundary by value");
    static_assert(std::is_trivially_destructible<FillEvent>::value,
                  "SpscQueue must be able to overwrite a slot without destruction");
    EXPECT_TRUE(std::is_trivially_copyable<FillEvent>::value);
}
