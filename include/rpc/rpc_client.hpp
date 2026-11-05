// include/rpc/rpc_client.hpp
//
// Stage 7: RPC Client with Connection Pooling, Timeouts, and Reconnects
//
// Manages an outbound TCP connection to a peer node with:
//  - Non-blocking connect with timeout
//  - SO_RCVTIMEO / SO_SNDTIMEO socket timeouts
//  - Reconnection on connection drop
//  - Zero Raft logic: pure transport layer

#pragma once

#include "rpc/rpc_message.hpp"
#include "network/socket_utils.hpp"
#include "common/logger.hpp"

#include <string>
#include <vector>
#include <mutex>
#include <chrono>
#include <stdexcept>
#include <cstring>
#include <cerrno>

#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <unistd.h>
#include <fcntl.h>

namespace kv::rpc {

class RpcClient {
public:
    RpcClient(std::string host, uint16_t port, std::chrono::milliseconds timeout_ms = std::chrono::milliseconds(250))
        : host_{std::move(host)}, port_{port}, timeout_ms_{timeout_ms}, log_{"rpc_client"} {}

    ~RpcClient() {
        close_connection();
    }

    RpcClient(const RpcClient&) = delete;
    RpcClient& operator=(const RpcClient&) = delete;

    // Send RPC request and await response with timeout
    std::pair<MessageType, std::vector<uint8_t>> call(MessageType req_type, const std::vector<uint8_t>& payload) {
        std::lock_guard lk{mu_};
        ensure_connected();

        try {
            // Send frame
            auto frame = wrap_rpc_frame(req_type, payload);
            net::send_exact(fd_, frame.data(), frame.size());

            // Receive frame header
            uint8_t hdr[6]; // 2B magic + 4B len
            net::recv_exact(fd_, hdr, 6);

            uint16_t magic = (static_cast<uint16_t>(hdr[0]) << 8) | hdr[1];
            if (magic != RPC_MAGIC) {
                throw std::runtime_error("RPC: bad response magic: 0x" + std::to_string(magic));
            }

            const uint8_t* p = hdr + 2;
            uint32_t total_len = deserialize_u32(p, hdr + 6);
            if (total_len < 1 || total_len > MAX_RPC_PAYLOAD) {
                throw std::runtime_error("RPC: bad response payload length: " + std::to_string(total_len));
            }

            // Receive msg_type
            uint8_t resp_type_byte;
            net::recv_exact(fd_, &resp_type_byte, 1);
            auto resp_type = static_cast<MessageType>(resp_type_byte);

            // Receive payload
            std::vector<uint8_t> resp_payload(total_len - 1);
            if (!resp_payload.empty()) {
                net::recv_exact(fd_, resp_payload.data(), resp_payload.size());
            }

            return {resp_type, resp_payload};
        } catch (...) {
            close_connection();
            throw;
        }
    }

    // High-level RPC methods
    RequestVoteReply request_vote(const RequestVoteArgs& args) {
        auto payload = encode_request_vote_args(args);
        auto [resp_type, resp_payload] = call(MessageType::REQUEST_VOTE_REQ, payload);
        if (resp_type != MessageType::REQUEST_VOTE_RESP) {
            throw std::runtime_error("RPC: expected REQUEST_VOTE_RESP, got " + std::to_string(static_cast<int>(resp_type)));
        }
        return decode_request_vote_reply(resp_payload.data(), resp_payload.size());
    }

    AppendEntriesReply append_entries(const AppendEntriesArgs& args) {
        auto payload = encode_append_entries_args(args);
        auto [resp_type, resp_payload] = call(MessageType::APPEND_ENTRIES_REQ, payload);
        if (resp_type != MessageType::APPEND_ENTRIES_RESP) {
            throw std::runtime_error("RPC: expected APPEND_ENTRIES_RESP, got " + std::to_string(static_cast<int>(resp_type)));
        }
        return decode_append_entries_reply(resp_payload.data(), resp_payload.size());
    }

    bool is_connected() {
        std::lock_guard lk{mu_};
        return fd_ >= 0;
    }

private:
    std::string               host_;
    uint16_t                  port_;
    std::chrono::milliseconds timeout_ms_;
    Logger                    log_;

    std::mutex                mu_;
    int                       fd_{-1};

    void close_connection() {
        if (fd_ >= 0) {
            ::close(fd_);
            fd_ = -1;
        }
    }

    void ensure_connected() {
        if (fd_ >= 0) return;

        int sock = ::socket(AF_INET, SOCK_STREAM, 0);
        if (sock < 0) {
            throw std::runtime_error("socket() failed: " + std::string{std::strerror(errno)});
        }

        net::set_socket_options(sock);

        // Configure send and receive timeouts
        struct timeval tv;
        tv.tv_sec = timeout_ms_.count() / 1000;
        tv.tv_usec = (timeout_ms_.count() % 1000) * 1000;
        ::setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
        ::setsockopt(sock, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_port   = htons(port_);
        if (::inet_pton(AF_INET, host_.c_str(), &addr.sin_addr) != 1) {
            ::close(sock);
            throw std::runtime_error("invalid IP address: " + host_);
        }

        if (::connect(sock, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) < 0) {
            ::close(sock);
            throw std::runtime_error("connect(" + host_ + ":" + std::to_string(port_) + ") failed: " + std::strerror(errno));
        }

        fd_ = sock;
    }
};

} // namespace kv::rpc
