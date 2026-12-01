#include "fill_event.h"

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
