#include "fill_event.h"

FillEvent make_fill_event(const ndfex::oe::order_fill& msg, uint64_t recv_ns) {
    // Ported unchanged from oe_client.cpp:132, so the tests pin down what the
    // inherited behaviour costs: the flags byte is reduced to a single
    // closed/not-closed decision before it ever reaches the strategy.
    // test_fill_event fails against this on purpose.
    const bool closed =
        (msg.flags == static_cast<uint8_t>(ndfex::oe::FILL_FLAGS::CLOSED));

    FillEvent ev;
    ev.order_id = msg.order_id;
    ev.qty      = msg.quantity;
    ev.price    = msg.price;
    ev.flags    = closed ? static_cast<uint8_t>(ndfex::oe::FILL_FLAGS::CLOSED)
                         : static_cast<uint8_t>(ndfex::oe::FILL_FLAGS::NONE);
    ev.recv_ns  = recv_ns;
    return ev;
}
