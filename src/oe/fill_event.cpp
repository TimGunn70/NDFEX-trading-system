#include "fill_event.h"

#include <cstring>

#include "oe_messages.h"

FillEvent make_fill_event(const ndfex::oe::order_fill& msg, uint64_t recv_ns) {
    FillEvent ev;
    ev.order_id = msg.order_id;
    ev.qty      = msg.quantity;
    ev.price    = msg.price;
    // The raw byte, uninterpreted. oe_client.cpp:132 still reduces this to
    // `flags == CLOSED`, which makes PARTIAL_FILL indistinguishable from NONE
    // and reports any unrecognised value as "not closed" — failing open on
    // precisely the frame worth noticing. That path goes when the duplicate
    // FillEvent in oe_client.h is retired. What the byte means is a decision
    // for the strategy thread, which owns the order records it affects.
    ev.flags    = msg.flags;
    ev.recv_ns  = recv_ns;
    return ev;
}

bool try_make_fill_event(const char* buf, size_t len, uint64_t recv_ns,
                         FillEvent& out) {
    // Ported from oe_client.cpp, which casts the socket buffer to order_fill
    // without consulting the frame length at all. test_fill_event fails
    // against this on purpose.
    (void)len;

    ndfex::oe::order_fill msg;
    std::memcpy(&msg, buf, sizeof(msg));
    out = make_fill_event(msg, recv_ns);
    return true;
}
