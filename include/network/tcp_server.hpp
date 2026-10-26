// include/network/tcp_server.hpp
//
// TcpServer — Stage 1/2 implementation.
//
// Architecture chosen: thread-per-connection.
//
// Why thread-per-connection (for now)?
//   - Simple to reason about: each connection is handled by exactly one thread.
//   - No shared state between connection threads except the KVStore (which is
//     protected by its own shared_mutex).
//   - Straightforward to test and debug.
//   - Appropriate for a low-to-medium number of concurrent clients.
//
// Limitations of thread-per-connection (documented, not hidden):
//   - Each thread costs ~8 MiB of virtual address space (default stack).
//   - Thread creation/teardown adds latency for short-lived connections.
//   - For thousands of concurrent connections, a thread pool or async I/O
//     (epoll) would be necessary.  We document this as a known limitation.
//   - In Stage 3 (concurrency), we'll investigate a thread pool alternative.
//
// Shutdown:
//   stop() closes the listening socket.  This causes the accept() loop to
//   return with EBADF, which the loop treats as a shutdown signal.
//   Connection-handler threads are detached; they exit when the client
//   disconnects or when the OS reclaims the socket after shutdown.
//   A production server would join or cancel them, but for now clean
//   detach is sufficient and avoids blocking the stop() caller.

#pragma once

#include "network/frame_io.hpp"
#include "network/request_handler.hpp"
#include "common/logger.hpp"

#include <atomic>
#include <memory>
#include <stdexcept>
#include <thread>
#include <unordered_set>
#include <mutex>

#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#include <arpa/inet.h>
#include <cstring>

namespace kv {

class TcpServer {
public:
    TcpServer(uint16_t port, std::shared_ptr<RequestHandler> handler)
        : port_{port}, handler_{std::move(handler)}, log_{"tcp_server"} {}

    ~TcpServer() {
        stop();
    }

    // Non-copyable, non-movable (owns OS resource fd)
    TcpServer(const TcpServer&)            = delete;
    TcpServer& operator=(const TcpServer&) = delete;

    // ── start() ──────────────────────────────────────────────────────────
    // Binds and listens on the configured port.
    // Launches the accept loop in a background thread.
    void start() {
        int fd = ::socket(AF_INET, SOCK_STREAM, 0);
        if (fd < 0) {
            throw std::runtime_error(std::string{"socket(): "} + std::strerror(errno));
        }

        net::set_socket_options(fd);

        sockaddr_in addr{};
        addr.sin_family      = AF_INET;
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);  // 127.0.0.1
        addr.sin_port        = htons(port_);

        if (::bind(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) < 0) {
            ::close(fd);
            throw std::runtime_error(std::string{"bind(): "} + std::strerror(errno));
        }

        if (::listen(fd, /*backlog=*/128) < 0) {
            ::close(fd);
            throw std::runtime_error(std::string{"listen(): "} + std::strerror(errno));
        }

        listen_fd_.store(fd, std::memory_order_release);
        running_.store(true, std::memory_order_release);
        accept_thread_ = std::thread{[this]{ accept_loop(); }};
    }

    // ── stop() ───────────────────────────────────────────────────────────
    // Signals the accept loop to exit and waits for it.
    void stop() {
        bool expected = true;
        if (!running_.compare_exchange_strong(expected, false)) return;

        int fd = listen_fd_.exchange(-1, std::memory_order_acq_rel);
        if (fd >= 0) {
            ::shutdown(fd, SHUT_RDWR);
            ::close(fd);
        }

        // Proactively unblock any active connection threads
        {
            std::lock_guard lk{tracker_->mu};
            for (int cfd : tracker_->fds) {
                ::shutdown(cfd, SHUT_RDWR);
            }
        }

        if (accept_thread_.joinable()) {
            accept_thread_.join();
        }
        log_.info("accept loop exited");
    }

private:
    struct ConnectionTracker {
        std::mutex mu;
        std::unordered_set<int> fds;
    };

    uint16_t                           port_;
    std::shared_ptr<RequestHandler>    handler_;
    Logger                             log_;

    std::atomic<int>                   listen_fd_{-1};
    std::atomic<bool>                  running_{false};
    std::thread                        accept_thread_;
    std::shared_ptr<ConnectionTracker> tracker_{std::make_shared<ConnectionTracker>()};

    // ── accept_loop ───────────────────────────────────────────────────────
    void accept_loop() {
        log_.info("accept_loop started on port {}", port_);
        while (running_.load(std::memory_order_acquire)) {
            int lfd = listen_fd_.load(std::memory_order_acquire);
            if (lfd < 0) break;

            sockaddr_in client_addr{};
            socklen_t   client_len = sizeof(client_addr);

            int client_fd = ::accept(lfd,
                                     reinterpret_cast<sockaddr*>(&client_addr),
                                     &client_len);
            if (client_fd < 0) {
                if (!running_.load(std::memory_order_acquire)) break;  // shutdown in progress
                if (errno == EINTR)   continue;
                log_.warn("accept() error: {}", std::strerror(errno));
                continue;
            }

            net::set_socket_options(client_fd);

            char ip_str[INET_ADDRSTRLEN];
            ::inet_ntop(AF_INET, &client_addr.sin_addr, ip_str, sizeof(ip_str));
            log_.info("new connection from {}:{}", ip_str, ntohs(client_addr.sin_port));

            {
                std::lock_guard lk{tracker_->mu};
                tracker_->fds.insert(client_fd);
            }

            // Launch a detached worker thread.
            // DO NOT capture `this`! Shared ownership via std::shared_ptr guarantees
            // safety if TcpServer is destructed while connections are closing.
            auto handler_copy = handler_;
            auto tracker_copy = tracker_;
            std::thread{[client_fd, handler_copy, tracker_copy] {
                connection_handler(client_fd, handler_copy);
                std::lock_guard lk{tracker_copy->mu};
                tracker_copy->fds.erase(client_fd);
            }}.detach();
        }
        log_.info("accept_loop exiting");
    }

    // ── connection_handler ────────────────────────────────────────────────
    //
    // Runs in its own thread. Does NOT depend on `this->log_` or `this->handler_`
    // to avoid use-after-free if the server object is destroyed while a client
    // connection is terminating.
    static void connection_handler(int client_fd, std::shared_ptr<RequestHandler> handler) {
        Logger log{"conn"};
        log.debug("connection_handler started for fd={}", client_fd);

        // RAII: always close the socket when this function exits.
        struct Guard {
            int fd;
            Logger& log;
            ~Guard() {
                ::close(fd);
                log.debug("connection fd={} closed", fd);
            }
        } guard{client_fd, log};

        while (true) {
            try {
                // 1. Read one complete framed request.
                proto::Request req = net::recv_request(client_fd);

                // 2. Dispatch to the state machine.
                proto::Response resp = handler->handle(req);

                // 3. Send the framed response back.
                net::send_response(client_fd, resp);

            } catch (const net::PeerClosedError&) {
                log.debug("fd={} peer closed connection", client_fd);
                break;
            } catch (const std::exception& ex) {
                log.warn("fd={} protocol error: {}", client_fd, ex.what());
                // Send an error response if we can, then close.
                try {
                    proto::Response err_resp;
                    err_resp.request_id = 0;
                    err_resp.status     = proto::Status::ERROR;
                    err_resp.value      = ex.what();
                    net::send_response(client_fd, err_resp);
                } catch (...) {}
                break;
            }
        }
    }
};

} // namespace kv
