#include "oe_client.h"
#include "oe_framing.h"

#include <sys/socket.h>
#include <arpa/inet.h>
#include <unistd.h>
#include <cstring>
#include <iostream>
#include <fstream>
#include <vector>
#include <utility>

std::ofstream logfile("oe_log.txt");

OEClient::OEClient(std::string host, int port)
    : host_(std::move(host)), port_(port), sock_fd_(-1), session_id_(0), seq_num_(0) {}

OEClient::~OEClient() {
    if (sock_fd_ >= 0) close(sock_fd_);
}

// Establish TCP connection to exchange
bool OEClient::connect() {
    sock_fd_ = socket(AF_INET, SOCK_STREAM, 0);
    if (sock_fd_ < 0) return false;

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port_);
    inet_pton(AF_INET, host_.c_str(), &addr.sin_addr);

    if (::connect(sock_fd_, (sockaddr*)&addr, sizeof(addr)) < 0) {
        std::cerr << "Connect failed: " << strerror(errno) << std::endl;
        return false;
    }
    if (!disable_sigpipe(sock_fd_)) {
        std::cerr << "disable_sigpipe failed: " << strerror(errno) << "\n";
        return false;
    }
    std::cout << "Connected to " << host_ << ":" << port_ << std::endl;
    return true;
}

// Send login request
bool OEClient::login(const char* username, const char* password, uint32_t client_id) {
    client_id_ = client_id;

    ndfex::oe::login msg{};
    msg.header.length     = sizeof(msg);
    msg.header.msg_type   = (uint8_t)ndfex::oe::MSG_TYPE::LOGIN;
    msg.header.version    = ndfex::oe::OE_PROTOCOL_VERSION;
    msg.header.seq_num    = ++seq_num_;
    msg.header.client_id  = client_id_;
    msg.header.session_id = 0;

    strncpy((char*)msg.username, username, 15);
    strncpy((char*)msg.password, password, 15);

    if (!send_raw(&msg, sizeof(msg))) {
        return false;
    }

    char buf[256];
    size_t len;
    if (!read_response(buf, sizeof(buf), len)) return false;

    auto* resp = reinterpret_cast<ndfex::oe::login_response*>(buf);
    if (resp->status != (uint8_t)ndfex::oe::LOGIN_STATUS::SUCCESS) {
        std::cerr << "Login failed, status: " << (int)resp->status << std::endl;
        return false;
    }

    session_id_ = resp->session_id;
    std::cout << "Login successful, session_id: " << session_id_ << std::endl;
    return true;
}

bool OEClient::send_raw(const void* data, size_t len) {
    bool sent = send_all(sock_fd_, data, len);
    if (sent) {
        log_message("SENT", data, len);
    }
    else {
        const int err = errno;  // read before any other call can overwrite it
        std::cerr << "OE send_raw failed: " << strerror(err)
                  << " (fd=" << sock_fd_ << ")" << std::endl;
    }
    return sent;
}

bool OEClient::read_response(char* buf, size_t buf_cap, size_t& out_len) {
    FrameReadResult result = read_frame(sock_fd_, buf, buf_cap, out_len);

    if (result == FrameReadResult::OK) {
        log_message("RECV", buf, out_len);
        return true;
    }
    else {
        // Every failure leaves this connection unusable: once framing is lost
        // on a TCP stream there is no way to find the start of the next message.
        std::cerr << "OE read_response failed: " << to_string(result)
                  << " (fd=" << sock_fd_ << ")" << std::endl;
        return false;
    }
}

// TODO(C7): This function returns false both for a REJECT and for a dead connection (framing failure).
// As a result, callers can't distinguish "keep trading" from "stop."
// Planning to create an enum return, and close the fd and stop trading on a connection failure
bool OEClient::wait_for_response() {
    char buf[256];
    size_t len;
    while (true) {
        if (!read_response(buf, sizeof(buf), len)) return false;
        auto* hdr = reinterpret_cast<ndfex::oe::oe_response_header*>(buf);

        if (hdr->msg_type == (uint8_t)ndfex::oe::MSG_TYPE::ACK) {
            auto* ack = reinterpret_cast<ndfex::oe::order_ack*>(buf);
            live_orders_.insert(ack->order_id);
            std::cout << "ACKed! order_id=" << ack->order_id << std::endl;
            return true;

        } else if (hdr->msg_type == (uint8_t)ndfex::oe::MSG_TYPE::REJECT) {
            auto* rej = reinterpret_cast<ndfex::oe::order_reject*>(buf);
            std::cerr << "REJECTED order_id=" << rej->order_id
                      << " reason=" << (int)rej->reject_reason << std::endl;
            if (on_reject_cb_) on_reject_cb_(rej->order_id);
            return false;

        } else if (hdr->msg_type == (uint8_t)ndfex::oe::MSG_TYPE::FILL) {
            // recv_ns is 0 here on purpose. This path only reaches a fill
            // while some caller happens to be blocked in wait_for_response,
            // which is finding C4 itself, so there is no arrival time worth
            // recording. The OE reader thread stamps it for real.
            FillEvent ev;
            if (!try_make_fill_event(buf, len, 0, ev)) {
                std::cerr << "OE FILL frame too short: len=" << len
                          << " need=" << sizeof(ndfex::oe::order_fill)
                          << std::endl;
                continue;  // TODO(C7): a malformed frame should be fatal, not skipped
            }

            const bool closed =
                (ev.flags == (uint8_t)ndfex::oe::FILL_FLAGS::CLOSED);

            std::cout << "Filled! order_id=" << ev.order_id
                      << " qty=" << ev.qty
                      << " price=" << ev.price << std::endl;

            if (on_fill_cb_) {
                on_fill_cb_(ev);
            }

            if (closed) {
                live_orders_.erase(ev.order_id);
                std::cout << "Order fully filled and closed." << std::endl;
                return true;
            }

        } else if (hdr->msg_type == (uint8_t)ndfex::oe::MSG_TYPE::CLOSE) {
            auto* cl = reinterpret_cast<ndfex::oe::order_closed*>(buf);
            live_orders_.erase(cl->order_id);
            std::cout << "Order closed. order_id=" << cl->order_id << std::endl;
            if (on_close_cb_) on_close_cb_(cl->order_id);
            return true;
        }
    }
}

void OEClient::log_message(const char* direction, const void* data, size_t len) {
    logfile << direction << " [" << len << " bytes]: ";
    const uint8_t* bytes = reinterpret_cast<const uint8_t*>(data);
    for (size_t i = 0; i < len; i++) {
        logfile << std::hex << (int)bytes[i] << " ";
    }
    logfile << std::dec << "\n";
    logfile.flush();
}

bool OEClient::send_new_order(uint64_t order_id, uint32_t symbol,
                               SIDE side, uint32_t qty, int32_t price) {
    ndfex::oe::new_order msg{};
    msg.header.length     = sizeof(msg);
    msg.header.msg_type   = (uint8_t)ndfex::oe::MSG_TYPE::NEW_ORDER;
    msg.header.version    = ndfex::oe::OE_PROTOCOL_VERSION;
    msg.header.seq_num    = ++seq_num_;
    msg.header.client_id  = client_id_;
    msg.header.session_id = session_id_;
    msg.order_id          = order_id;
    msg.symbol            = symbol;
    msg.side              = side;
    msg.quantity          = qty;
    msg.price             = price;
    msg.flags             = 0;

    if (!send_raw(&msg, sizeof(msg))) {
        return false;
    }
    return wait_for_response();
}

void OEClient::send_new_order_no_wait(uint64_t order_id, uint32_t symbol,
                                       SIDE side, uint32_t qty, int32_t price) {
    ndfex::oe::new_order msg{};
    msg.header.length     = sizeof(msg);
    msg.header.msg_type   = (uint8_t)ndfex::oe::MSG_TYPE::NEW_ORDER;
    msg.header.version    = ndfex::oe::OE_PROTOCOL_VERSION;
    msg.header.seq_num    = ++seq_num_;
    msg.header.client_id  = client_id_;
    msg.header.session_id = session_id_;
    msg.order_id          = order_id;
    msg.symbol            = symbol;
    msg.side              = side;
    msg.quantity          = qty;
    msg.price             = price;
    msg.flags             = 0;

    if (!send_raw(&msg, sizeof(msg))) {
       // TODO(C7): the failure is logged in send_raw but can't reach the caller, because the function returns void
    }

    // No wait_for_response() — caller collects ACKs separately
}

bool OEClient::delete_order(uint64_t order_id) {
    ndfex::oe::delete_order msg{};
    msg.header.length     = sizeof(msg);
    msg.header.msg_type   = (uint8_t)ndfex::oe::MSG_TYPE::DELETE_ORDER;
    msg.header.version    = ndfex::oe::OE_PROTOCOL_VERSION;
    msg.header.seq_num    = ++seq_num_;
    msg.header.client_id  = client_id_;
    msg.header.session_id = session_id_;
    msg.order_id          = order_id;

    if (!send_raw(&msg, sizeof(msg))) {
        return false;
    }
    return wait_for_response();
}

bool OEClient::modify_order(uint64_t order_id, SIDE side,
                             uint32_t qty, int32_t price) {
    ndfex::oe::modify_order msg{};
    msg.header.length     = sizeof(msg);
    msg.header.msg_type   = (uint8_t)ndfex::oe::MSG_TYPE::MODIFY_ORDER;
    msg.header.version    = ndfex::oe::OE_PROTOCOL_VERSION;
    msg.header.seq_num    = ++seq_num_;
    msg.header.client_id  = client_id_;
    msg.header.session_id = session_id_;
    msg.order_id          = order_id;
    msg.side              = side;
    msg.quantity          = qty;
    msg.price             = price;
    
    if (!send_raw(&msg, sizeof(msg))) {
        return false;
    }
    return wait_for_response();
}

void OEClient::cancel_all_open_orders() {
    // Snapshot to avoid mutation while iterating
    std::vector<uint64_t> to_cancel(live_orders_.begin(), live_orders_.end());
    std::cout << "cancel_all_open_orders: " << to_cancel.size() << " orders" << std::endl;
    for (uint64_t oid : to_cancel) {
        delete_order(oid);
    }
}

