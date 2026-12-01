#pragma once

#include <cstdint>

#include "oe_messages.h"

// A fill as it crosses from the OE reader thread to the strategy thread.
//
// Deliberately NOT carried here: symbol and side. The exchange does not put
// them on the wire (ndfex::oe::order_fill has neither), so somebody would have
// to look them up from the order records — and the strategy thread is their
// sole writer (ARCHITECTURE 3.1). Having the OE reader resolve them would mean
// either sharing that map or duplicating it, which is finding M1 all over
// again. The strategy does the lookup on the pop side instead.
struct FillEvent {
    uint64_t order_id;
    uint32_t qty;
    int32_t  price;
    uint8_t  flags;    // raw ndfex::oe::FILL_FLAGS byte, uninterpreted
    uint64_t recv_ns;  // stamped by the OE reader as the frame arrives
};

// Pure conversion: no clock, no socket, no lookup. recv_ns is supplied by the
// caller so the timestamp records when the frame came off the socket rather
// than when anyone got around to converting it.
FillEvent make_fill_event(const ndfex::oe::order_fill& msg, uint64_t recv_ns);
