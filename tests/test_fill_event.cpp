// M1/C4 — the fill event that crosses the SPSC queue from the OE reader
// thread to the strategy thread.
//
// The point of these tests is what the event does NOT do. It does not resolve
// symbol or side (the strategy owns order records — ARCHITECTURE 3.1), it does
// not interpret the flags byte, and it does not read a clock. Each of those
// would put a decision in the wrong thread.

#include <cstring>
#include <type_traits>
#include <vector>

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

// ---------------------------------------------------------------------------
// try_make_fill_event - the length guard on the byte-level entry point.
//
// P2 class, OE side. oe_client.cpp reads a FILL frame out of the socket buffer
// and casts it to order_fill without ever checking that the frame is long
// enough to hold one. A truncated frame is therefore read as a full 33 bytes,
// and whatever happened to be in the tail becomes an order_id, a quantity and
// a price that get booked as a real fill.
//
// The buffers below are sized to exactly `len` and heap allocated on purpose:
// an over-read runs off the end of the allocation where ASan can see it,
// rather than into a reused stack array where it would be silent.
// ---------------------------------------------------------------------------

namespace {

std::vector<char> frame_bytes(size_t len, uint8_t flags) {
    const ndfex::oe::order_fill msg = wire_fill(0xABCDEF01ULL, 5, 777, flags);
    std::vector<char> buf(len);
    std::memcpy(buf.data(), &msg, len < sizeof(msg) ? len : sizeof(msg));
    return buf;
}

}  // namespace

TEST(try_make_fill_event_rejects_truncated_frame) {
    const size_t full = sizeof(ndfex::oe::order_fill);
    FillEvent out;
    std::memset(&out, 0xAA, sizeof(out));
    const FillEvent before = out;

    std::vector<char> buf = frame_bytes(full - 1, 0);
    EXPECT_FALSE(try_make_fill_event(buf.data(), buf.size(), 99, out));

    // A rejected frame must leave the caller's event alone, not half-fill it.
    EXPECT_EQ(std::memcmp(&out, &before, sizeof(out)), 0);
}

TEST(try_make_fill_event_rejects_empty_frame) {
    FillEvent out;
    EXPECT_FALSE(try_make_fill_event(nullptr, 0, 99, out));
}

TEST(try_make_fill_event_accepts_exact_size) {
    const size_t full = sizeof(ndfex::oe::order_fill);
    std::vector<char> buf = frame_bytes(full, 2);
    FillEvent out;

    EXPECT_TRUE(try_make_fill_event(buf.data(), buf.size(), 99, out));
    EXPECT_EQ(out.order_id, 0xABCDEF01ULL);
    EXPECT_EQ(out.qty, 5u);
    EXPECT_EQ(out.price, 777);
    EXPECT_EQ(out.flags, 2);
    EXPECT_EQ(out.recv_ns, 99u);
}

// A frame longer than the struct is legal: the protocol may grow, and
// read_frame hands over whatever hdr.length said. Trailing bytes are ignored.
TEST(try_make_fill_event_accepts_oversize_frame) {
    const size_t full = sizeof(ndfex::oe::order_fill);
    std::vector<char> buf = frame_bytes(full + 16, 1);
    FillEvent out;

    EXPECT_TRUE(try_make_fill_event(buf.data(), buf.size(), 7, out));
    EXPECT_EQ(out.order_id, 0xABCDEF01ULL);
    EXPECT_EQ(out.flags, 1);
}
