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
        listen_fd_ = ::socket(AF_INET, SOCK_STREAM, 0);
        if (listen_fd_ < 0) {
            throw std::runtime_error(std::string{"socket(): "} + std::strerror(errno));
        }

        net::set_socket_options(listen_fd_);

        sockaddr_in addr{};
        addr.sin_family      = AF_INET;
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);  // 127.0.0.1
        addr.sin_port        = htons(port_);

        if (::bind(listen_fd_, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) < 0) {
            ::close(listen_fd_);
            listen_fd_ = -1;
            throw std::runtime_error(std::string{"bind(): "} + std::strerror(errno));
        }

        if (::listen(listen_fd_, /*backlog=*/128) < 0) {
            ::close(listen_fd_);
            listen_fd_ = -1;
            throw std::runtime_error(std::string{"listen(): "} + std::strerror(errno));
        }

        running_.store(true, std::memory_order_release);
        accept_thread_ = std::thread{[this]{ accept_loop(); }};
    }

    // ── stop() ───────────────────────────────────────────────────────────
    // Signals the accept loop to exit and waits for it.
    void stop() {
        bool expected = true;
        if (!running_.compare_exchange_strong(expected, false)) return;

        if (listen_fd_ >= 0) {
            ::shutdown(listen_fd_, SHUT_RDWR);
            ::close(listen_fd_);
            listen_fd_ = -1;
        }

        if (accept_thread_.joinable()) {
            accept_thread_.join();
        }
        log_.info("accept loop exited");
    }

private:
    uint16_t                        port_;
    std::shared_ptr<RequestHandler> handler_;
    Logger                          log_;

    int                 listen_fd_{-1};
    std::atomic<bool>   running_{false};
    std::thread         accept_thread_;

    // ── accept_loop ───────────────────────────────────────────────────────
    void accept_loop() {
        log_.info("accept_loop started on port {}", port_);
        while (running_.load(std::memory_order_acquire)) {
            sockaddr_in client_addr{};
            socklen_t   client_len = sizeof(client_addr);

            int client_fd = ::accept(listen_fd_,
                                     reinterpret_cast<sockaddr*>(&client_addr),
                                     &client_len);
            if (client_fd < 0) {
                if (!running_.load()) break;  // shutdown in progress
                if (errno == EINTR)   continue;
                log_.warn("accept() error: {}", std::strerror(errno));
                continue;
            }

            net::set_socket_options(client_fd);

            char ip_str[INET_ADDRSTRLEN];
            ::inet_ntop(AF_INET, &client_addr.sin_addr, ip_str, sizeof(ip_str));
            log_.info("new connection from {}:{}", ip_str, ntohs(client_addr.sin_port));

            // Launch a detached thread for this connection.
            // The thread captures client_fd by value; it owns the fd.
            std::thread{[this, client_fd]{ connection_handler(client_fd); }}.detach();
        }
        log_.info("accept_loop exiting");
    }

    // ── connection_handler ────────────────────────────────────────────────
    //
    // Runs in its own thread.  Reads framed requests, dispatches to the
    // RequestHandler, writes framed responses.  Loops until the peer closes
    // the connection or an error occurs.
    //
    // This is the "inner loop" of the server.  Correctness of frame reading
    // and writing is crucial: see frame_io.hpp and socket_utils.hpp.
    void connection_handler(int client_fd) {
        log_.debug("connection_handler started for fd={}", client_fd);
        // RAII: always close the socket when this function exits.
        struct Guard {
            int fd;
            Logger& log;
            ~Guard() {
                ::close(fd);
                log.debug("connection fd={} closed", fd);
            }
        } guard{client_fd, log_};

        while (true) {
            try {
                // 1. Read one complete framed request.
                proto::Request req = net::recv_request(client_fd);

                // 2. Dispatch to the state machine.
                proto::Response resp = handler_->handle(req);

                // 3. Send the framed response back.
                net::send_response(client_fd, resp);

            } catch (const net::PeerClosedError&) {
                log_.debug("fd={} peer closed connection", client_fd);
                break;
            } catch (const std::exception& ex) {
                log_.warn("fd={} protocol error: {}", client_fd, ex.what());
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
