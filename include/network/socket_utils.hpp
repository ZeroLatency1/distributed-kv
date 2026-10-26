// include/network/socket_utils.hpp
//
// Low-level POSIX socket helpers.
//
// These functions handle the fundamental unreliability of TCP I/O:
//   recv() and send() may transfer fewer bytes than requested.
//   These helpers loop until the full requested number of bytes have been
//   transferred or a genuine error/EOF occurs.
//
// WHY LOOPS?
//   The POSIX specification says recv() returns:
//     > 0   : bytes actually received (may be less than requested)
//     = 0   : connection closed by peer (EOF)
//     < 0   : error (check errno)
//   The kernel is allowed to return a partial buffer at any time —
//   especially when the socket buffer is nearly full, or the OS decides
//   to wake a sleeping recv() early.  Relying on a single recv() call
//   to deliver a complete message is a classic and common bug.

#pragma once

#include <cstdint>
#include <cstddef>
#include <cerrno>
#include <cstring>
#include <stdexcept>
#include <sys/socket.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <unistd.h>

namespace kv::net {

// ─── Exception for connection close vs. error ─────────────────────────────

struct PeerClosedError : std::runtime_error {
    PeerClosedError() : std::runtime_error("connection closed by peer") {}
};

struct SocketError : std::runtime_error {
    explicit SocketError(const char* what) : std::runtime_error(what) {}
};

// ─── recv_exact ───────────────────────────────────────────────────────────
//
// Reads exactly `n` bytes into `buf` from socket `fd`.
// Throws PeerClosedError if the remote side closes the connection.
// Throws SocketError on a genuine socket error.
//
// This function loops because one recv() call may return fewer bytes.

inline void recv_exact(int fd, void* buf, std::size_t n) {
    auto* ptr = static_cast<uint8_t*>(buf);
    std::size_t remaining = n;
    while (remaining > 0) {
        ssize_t got = ::recv(fd, ptr, remaining, 0);
        if (got == 0) throw PeerClosedError{};
        if (got < 0) {
            if (errno == EINTR) continue;   // signal interrupted us; retry
            throw SocketError{std::strerror(errno)};
        }
        ptr       += static_cast<std::size_t>(got);
        remaining -= static_cast<std::size_t>(got);
    }
}

// ─── send_exact ───────────────────────────────────────────────────────────
//
// Sends exactly `n` bytes from `buf` to socket `fd`.
// Throws SocketError if sending fails.
//
// Like recv(), send() may transfer fewer bytes than requested when the
// kernel's send buffer is full.  We loop until all bytes are sent.

inline void send_exact(int fd, const void* buf, std::size_t n) {
    const auto* ptr = static_cast<const uint8_t*>(buf);
    std::size_t remaining = n;
    while (remaining > 0) {
        // MSG_NOSIGNAL: don't raise SIGPIPE if peer closes; return EPIPE instead.
        ssize_t sent = ::send(fd, ptr, remaining, MSG_NOSIGNAL);
        if (sent < 0) {
            if (errno == EINTR) continue;
            throw SocketError{std::strerror(errno)};
        }
        ptr       += static_cast<std::size_t>(sent);
        remaining -= static_cast<std::size_t>(sent);
    }
}

// ─── set_socket_options ───────────────────────────────────────────────────
//
// Apply sensible defaults to a connected socket.
//   SO_REUSEADDR : allow reuse of port immediately after server restart
//   TCP_NODELAY  : disable Nagle; send small packets immediately
//                  (important for request-response latency measurement)

inline void set_socket_options(int fd) {
    int val = 1;
    ::setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &val, sizeof(val));
    ::setsockopt(fd, IPPROTO_TCP, TCP_NODELAY,  &val, sizeof(val));
}

} // namespace kv::net
