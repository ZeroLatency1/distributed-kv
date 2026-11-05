// include/rpc/rpc_server.hpp
//
// Stage 7: RPC Server for Inbound Peer Communications
//
// Listens on peer_port (distinct from client_port).
// Decoupled dispatch: calls registered RPC callbacks (RequestVote, AppendEntries).

#pragma once

#include "rpc/rpc_message.hpp"
#include "network/socket_utils.hpp"
#include "common/logger.hpp"

#include <functional>
#include <thread>
#include <atomic>
#include <unordered_set>
#include <mutex>
#include <memory>
#include <cstring>
#include <cerrno>

#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <unistd.h>

namespace kv::rpc {

class RpcDispatcher {
public:
    virtual ~RpcDispatcher() = default;

    virtual RequestVoteReply handle_request_vote(const RequestVoteArgs& args) = 0;
    virtual AppendEntriesReply handle_append_entries(const AppendEntriesArgs& args) = 0;
};

class RpcServer {
public:
    RpcServer(uint16_t port, std::shared_ptr<RpcDispatcher> dispatcher)
        : port_{port}, dispatcher_{std::move(dispatcher)}, log_{"rpc_server"} {}

    ~RpcServer() {
        stop();
    }

    void start() {
        int fd = ::socket(AF_INET, SOCK_STREAM, 0);
        if (fd < 0) {
            throw std::runtime_error("RPC socket(): " + std::string{std::strerror(errno)});
        }

        net::set_socket_options(fd);

        sockaddr_in addr{};
        addr.sin_family      = AF_INET;
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        addr.sin_port        = htons(port_);

        if (::bind(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) < 0) {
            ::close(fd);
            throw std::runtime_error("RPC bind(" + std::to_string(port_) + "): " + std::strerror(errno));
        }

        if (::listen(fd, 64) < 0) {
            ::close(fd);
            throw std::runtime_error("RPC listen(): " + std::string{std::strerror(errno)});
        }

        listen_fd_.store(fd, std::memory_order_release);
        running_.store(true, std::memory_order_release);
        accept_thread_ = std::thread{[this]{ accept_loop(); }};
        log_.info("RpcServer listening on port {}", port_);
    }

    void stop() {
        bool expected = true;
        if (!running_.compare_exchange_strong(expected, false)) return;

        int fd = listen_fd_.exchange(-1, std::memory_order_acq_rel);
        if (fd >= 0) {
            ::shutdown(fd, SHUT_RDWR);
            ::close(fd);
        }

        {
            std::lock_guard lk{tracker_->mu};
            for (int cfd : tracker_->fds) {
                ::shutdown(cfd, SHUT_RDWR);
            }
        }

        if (accept_thread_.joinable()) {
            accept_thread_.join();
        }
        log_.info("RpcServer stopped");
    }

private:
    struct ConnectionTracker {
        std::mutex mu;
        std::unordered_set<int> fds;
    };

    uint16_t                           port_;
    std::shared_ptr<RpcDispatcher>     dispatcher_;
    Logger                             log_;

    std::atomic<int>                   listen_fd_{-1};
    std::atomic<bool>                  running_{false};
    std::thread                        accept_thread_;
    std::shared_ptr<ConnectionTracker> tracker_{std::make_shared<ConnectionTracker>()};

    void accept_loop() {
        while (running_.load(std::memory_order_acquire)) {
            int lfd = listen_fd_.load(std::memory_order_acquire);
            if (lfd < 0) break;

            sockaddr_in client_addr{};
            socklen_t   client_len = sizeof(client_addr);

            int client_fd = ::accept(lfd, reinterpret_cast<sockaddr*>(&client_addr), &client_len);
            if (client_fd < 0) {
                if (!running_.load(std::memory_order_acquire)) break;
                if (errno == EINTR) continue;
                continue;
            }

            net::set_socket_options(client_fd);

            {
                std::lock_guard lk{tracker_->mu};
                tracker_->fds.insert(client_fd);
            }

            auto disp = dispatcher_;
            auto trk  = tracker_;
            std::thread{[client_fd, disp, trk] {
                connection_handler(client_fd, disp);
                std::lock_guard lk{trk->mu};
                trk->fds.erase(client_fd);
            }}.detach();
        }
    }

    static void connection_handler(int fd, std::shared_ptr<RpcDispatcher> dispatcher) {
        struct FdGuard {
            int fd;
            ~FdGuard() { ::close(fd); }
        } guard{fd};

        while (true) {
            try {
                uint8_t hdr[6]; // 2B magic + 4B len
                net::recv_exact(fd, hdr, 6);

                uint16_t magic = (static_cast<uint16_t>(hdr[0]) << 8) | hdr[1];
                if (magic != RPC_MAGIC) break;

                const uint8_t* p = hdr + 2;
                uint32_t total_len = deserialize_u32(p, hdr + 6);
                if (total_len < 1 || total_len > MAX_RPC_PAYLOAD) break;

                uint8_t type_byte;
                net::recv_exact(fd, &type_byte, 1);
                auto msg_type = static_cast<MessageType>(type_byte);

                std::vector<uint8_t> payload(total_len - 1);
                if (!payload.empty()) {
                    net::recv_exact(fd, payload.data(), payload.size());
                }

                // Dispatch to handler
                if (msg_type == MessageType::REQUEST_VOTE_REQ) {
                    auto args = decode_request_vote_args(payload.data(), payload.size());
                    auto reply = dispatcher->handle_request_vote(args);
                    auto resp_payload = encode_request_vote_reply(reply);
                    auto frame = wrap_rpc_frame(MessageType::REQUEST_VOTE_RESP, resp_payload);
                    net::send_exact(fd, frame.data(), frame.size());
                } else if (msg_type == MessageType::APPEND_ENTRIES_REQ) {
                    auto args = decode_append_entries_args(payload.data(), payload.size());
                    auto reply = dispatcher->handle_append_entries(args);
                    auto resp_payload = encode_append_entries_reply(reply);
                    auto frame = wrap_rpc_frame(MessageType::APPEND_ENTRIES_RESP, resp_payload);
                    net::send_exact(fd, frame.data(), frame.size());
                } else {
                    // Unknown type
                    break;
                }
            } catch (...) {
                break;
            }
        }
    }
};

} // namespace kv::rpc
