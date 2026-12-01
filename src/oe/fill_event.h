#pragma once

#include <cstddef>
#include <cstdint>

// Forward declared rather than included. oe_messages.h pulls in messages.h,
// whose file-scope MAGIC_NUMBER globals are the strict-aliasing UB of finding
// M3 and get their own copy in every translation unit that sees them. Only
// make_fill_event's parameter needs the type, and a reference parameter is
// satisfied by a declaration, so consumers that just want FillEvent do not
// pay for it. The definition is included in fill_event.cpp.
namespace ndfex {
namespace oe {
struct order_fill;
}  // namespace oe
}  // namespace ndfex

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

// Byte-level entry point, for callers holding a frame straight off the socket.
// Returns false and leaves `out` untouched if len is too short to hold an
// order_fill; a truncated frame must never become a half-populated fill. A
// longer frame is accepted and the trailing bytes ignored.
bool try_make_fill_event(const char* buf, size_t len, uint64_t recv_ns,
                         FillEvent& out);
