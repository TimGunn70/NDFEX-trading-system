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
    // Checked before the copy, not after: memcpy reads sizeof(order_fill)
    // bytes regardless of what the frame actually holds, so a truncated FILL
    // would pull whatever follows it in the socket buffer into an order_id,
    // a quantity and a price, and book it as a real fill.
    if (len < sizeof(ndfex::oe::order_fill)) return false;

    ndfex::oe::order_fill msg;
    std::memcpy(&msg, buf, sizeof(msg));
    out = make_fill_event(msg, recv_ns);
    return true;
}
